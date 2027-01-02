#include "unitedone/executor/script_engine.hpp"

#include <atomic>
#include <cstring>

#include "unitedone/bytecode.hpp"
#include "unitedone/executor/vm_dispatch.hpp"
#include "unitedone/game.hpp"
#include "unitedone/luau_compiler.hpp"

#if defined(__APPLE__) || defined(__ANDROID__)
extern "C" {
int u1_platform_clipboard_set(const char* text);
char* u1_platform_clipboard_get(void);
void u1_platform_clipboard_free(char* text);
int u1_platform_is_active(void);
int u1_platform_http_request(const char* method, const char* url, const char* headers, const char* body,
                        size_t bodyLength, int timeoutMs, int* status, char** responseHeaders,
                        char** responseBody, size_t* responseBodyLength, char** error);
void u1_platform_http_free(char* text);
void u1_platform_console_write(int kind, const char* text);
void u1_platform_console_clear(void);
void u1_platform_console_name(const char* name);
void u1_platform_messagebox(const char* text, const char* title);
int u1_platform_custom_asset(const char* relativePath, const char* data, size_t size, char** outUrl,
                        char** outError);
void u1_platform_draw_create(int id, const char* type);
void u1_platform_draw_update(int id, const char* property, const char* value);
void u1_platform_draw_destroy(int id);
int u1_platform_ws_open(const char* url, char** outError);
int u1_platform_ws_send(int id, const char* data, size_t length);
void u1_platform_ws_close(int id);
int u1_platform_ws_poll(int* outId, int* outKind, char** outPayload);
}
#endif

namespace unitedone::executor {

namespace {

// Runs an executor chunk on the scheduler-owned thread task.spawn created for
// it, catching errors so they still reach the executor console. The begin()
// claim makes sure a chunk only ever runs once even when the backend has to
// hand it to more than one scheduler entry point; a failure to reach the claim
// helper is reported to the console instead of ending silently.
constexpr const char* kRunnerSource =
    "local fn = ...\n"
    "if fn == nil then return end\n"
    "local okc, claimed = pcall(__unitedone_runner_begin)\n"
    "if not okc then rconsoleerr('[unitedone] runner begin failed: ' .. tostring(claimed)) return end\n"
    "if not claimed then return end\n"
    "local ok, err = pcall(fn)\n"
    "pcall(__unitedone_runner_end)\n"
    "if not ok then rconsoleerr(tostring(err)) end\n";

// Loads kRunnerSource into the global state once and stores it in the
// executor environment table as "__unitedone_runner".
bool installRunner(LuauVm& vm, LuauEnvironment& environment, const std::optional<OpcodeMap>& map,
                   void* globalState) {
  if (!globalState || !map || !map->valid()) return false;
  const LuauVm::Api& api = vm.api();
  if (!api.load || !api.gettop || !api.settop || !api.type) return false;
  LuauCompileResult compiled = compileLuauSource(kRunnerSource, 1, 2);
  if (!compiled.ok) return false;
  auto encoded = encodeBytecodeForBuild(compiled.bytecode, *map);
  if (!encoded) return false;
  auto* L = static_cast<LuauVm::State*>(globalState);
  const int top = api.gettop(L);
  if (api.load(L, "=unitedone_runner", encoded->data(), encoded->size(), 0) != 0) {
    api.settop(L, top);
    return false;
  }
  // Same treatment as every other executor chunk: the runner is an executor
  // closure and its prototype tree carries the unrestricted capability mask
  // (luau_load leaves Proto.userdata null, which selects zero capabilities for
  // the runner's own frame).
  if (api.topointer) {
    void* closure = const_cast<void*>(api.topointer(L, -1));
    environment.registerClosure(closure);
    environment.grantProtoCapabilities(closure);
  }
  environment.applyGlobalEnvironment(L);
  if (!environment.storeEnvValue(L, "__unitedone_runner")) {
    api.settop(L, top);
    return false;
  }
  return true;
}

}  // namespace

InProcessVmBackend::InProcessVmBackend(LuauVm vm, void* globalStateOverride)
    : vm_(std::move(vm)), globalStateOverride_(globalStateOverride) {}

bool InProcessVmBackend::available(std::string& reason) const {
  if (!vm_.valid()) {
    reason = "no game attached";
    return false;
  }
  if (!vm_.isInProcess()) {
    reason = "in-process Luau backend requires UnitedOne to be loaded inside the Roblox process";
    return false;
  }
  std::string missing;
  const auto need = [&](void* pointer, const char* name) {
    if (pointer) return;
    if (!missing.empty()) missing += ", ";
    missing += name;
  };
  need(reinterpret_cast<void*>(vm_.api().newthread), "lua_newthread");
  need(reinterpret_cast<void*>(vm_.api().load), "luau_load");
  if (!vm_.api().pcall && !vm_.api().resume) {
    need(nullptr, "lua_pcall (or lua_resume)");
  }
  need(reinterpret_cast<void*>(vm_.api().tolstring), "luaL_tolstring");
  if (!missing.empty()) {
    reason = "missing Luau entry points: " + missing +
             " (add them to the runtime offset set, e.g. \"Luau.lua_newthread\": "
             "{ \"kind\": \"rva\", \"value\": ... })";
    return false;
  }
  const auto invalid = vm_.invalidEntryPoints();
  if (!invalid.empty()) {
    reason = "Luau entry points do not point into executable memory:";
    for (const std::string& name : invalid) reason += " " + name;
    reason += " (the offset set does not match this binary)";
    return false;
  }
  reason.clear();
  return true;
}

void* InProcessVmBackend::globalState() {
  if (globalStateOverride_) return globalStateOverride_;
  auto state = vm_.globalState();
  return state ? *state : nullptr;
}

void* InProcessVmBackend::newThread(void* globalState, void* from) {
  if (!globalState || !vm_.api().newthread) return nullptr;
  // A thread created from the global state carries the main state's thread
  // data, which has no script context: threads spawned from it (task.spawn)
  // are never resumed by the game's scheduler. Creating the executor thread
  // from the game thread whose resumption triggered this run gives it that
  // thread's script context.
  LuauVm::State* parent =
      static_cast<LuauVm::State*>(from ? from : globalState);
  void* thread = vm_.api().newthread(parent);
  if (thread && environment_) {
    environment_->registerThread(thread);
    // Roblox's userthread hook copies the parent's thread data, which carries
    // identity 0 (the main state is not a script); give the executor thread
    // the configured identity and its matching capabilities.
    environment_->initializeThreadIdentity(thread, identity_);
  }
  return thread;
}

bool InProcessVmBackend::prepare(void* globalState, std::string* reason) {
  if (!environment_) environment_ = std::make_unique<LuauEnvironment>(vm_.api());
  environment_->setOpcodeMap(opcodeMap_);
  environment_->setFilesystem(filesystem_);
  environment_->setLayout(vm_.layout());
#if defined(__APPLE__) || defined(__ANDROID__)
  LuauEnvironment::Platform platform;
  platform.readClipboard = []() -> std::string {
    char* text = u1_platform_clipboard_get();
    if (!text) return std::string();
    std::string value(text);
    u1_platform_clipboard_free(text);
    return value;
  };
  platform.writeClipboard = [](std::string_view text) -> bool {
    const std::string owned(text);
    return u1_platform_clipboard_set(owned.c_str()) != 0;
  };
  platform.isActive = []() -> bool { return u1_platform_is_active() != 0; };
  platform.httpRequest = [](const HttpRequest& request, HttpResponse& response,
                            std::string& error) -> bool {
    std::string headerLines;
    for (const auto& header : request.headers) {
      headerLines += header.first;
      headerLines += ": ";
      headerLines += header.second;
      headerLines += "\n";
    }
    int status = 0;
    char* responseHeaders = nullptr;
    char* responseBody = nullptr;
    size_t responseBodyLength = 0;
    char* errorText = nullptr;
    const int rc = u1_platform_http_request(
        request.method.c_str(), request.url.c_str(), headerLines.c_str(), request.body.data(),
        request.body.size(), request.timeoutMs, &status, &responseHeaders, &responseBody,
        &responseBodyLength, &errorText);
    if (rc != 0) {
      error = errorText ? std::string(errorText) : std::string("request failed");
      if (errorText) u1_platform_http_free(errorText);
      return false;
    }
    response.status = status;
    if (responseBody) response.body.assign(responseBody, responseBodyLength);
    if (responseHeaders) {
      const std::string lines(responseHeaders);
      size_t start = 0;
      while (start <= lines.size()) {
        size_t end = lines.find('\n', start);
        if (end == std::string::npos) end = lines.size();
        const std::string line = lines.substr(start, end - start);
        const size_t colon = line.find(':');
        if (colon != std::string::npos) {
          std::string name = line.substr(0, colon);
          std::string value = line.substr(colon + 1);
          while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
            value.erase(value.begin());
          }
          while (!value.empty() && value.back() == '\r') value.pop_back();
          if (!name.empty()) response.headers.emplace_back(std::move(name), std::move(value));
        }
        if (end == lines.size()) break;
        start = end + 1;
      }
    }
    if (responseHeaders) u1_platform_http_free(responseHeaders);
    if (responseBody) u1_platform_http_free(responseBody);
    return true;
  };
  platform.consoleWrite = [](std::string_view text, int kind) {
    const std::string owned(text);
    u1_platform_console_write(kind, owned.c_str());
  };
  platform.consoleClear = []() { u1_platform_console_clear(); };
  platform.consoleName = [](std::string_view name) {
    const std::string owned(name);
    u1_platform_console_name(owned.c_str());
  };
  platform.messageBox = [](std::string_view text, std::string_view title) {
    const std::string ownedText(text);
    const std::string ownedTitle(title);
    u1_platform_messagebox(ownedText.c_str(), ownedTitle.c_str());
  };
  platform.customAsset = [](std::string_view path, std::string_view data, std::string& url,
                            std::string& error) -> bool {
    const std::string ownedPath(path);
    const std::string ownedData(data);
    char* urlText = nullptr;
    char* errorText = nullptr;
    const int rc = u1_platform_custom_asset(ownedPath.c_str(), ownedData.data(), ownedData.size(),
                                       &urlText, &errorText);
    if (rc == 0) {
      error = errorText ? std::string(errorText) : std::string("failed");
      if (errorText) u1_platform_http_free(errorText);
      return false;
    }
    url = urlText ? std::string(urlText) : std::string();
    if (urlText) u1_platform_http_free(urlText);
    return true;
  };
  platform.drawCreate = [](int id, std::string_view type) {
    const std::string owned(type);
    u1_platform_draw_create(id, owned.c_str());
  };
  platform.drawUpdate = [](int id, std::string_view property, std::string_view value) {
    const std::string ownedProperty(property);
    const std::string ownedValue(value);
    u1_platform_draw_update(id, ownedProperty.c_str(), ownedValue.c_str());
  };
  platform.drawDestroy = [](int id) { u1_platform_draw_destroy(id); };
  platform.webSocketOpen = [](std::string_view url, std::string& error) -> int {
    const std::string owned(url);
    char* errorText = nullptr;
    const int id = u1_platform_ws_open(owned.c_str(), &errorText);
    if (id <= 0) {
      error = errorText ? std::string(errorText) : std::string("connection failed");
      if (errorText) u1_platform_http_free(errorText);
      return 0;
    }
    return id;
  };
  platform.webSocketSend = [](int id, std::string_view data) -> bool {
    return u1_platform_ws_send(id, data.data(), data.size()) != 0;
  };
  platform.webSocketClose = [](int id) { u1_platform_ws_close(id); };
  platform.webSocketPoll = [](int& id, int& kind, std::string& payload) -> bool {
    char* text = nullptr;
    const int rc = u1_platform_ws_poll(&id, &kind, &text);
    if (rc == 0) return false;
    payload = text ? std::string(text) : std::string();
    if (text) u1_platform_http_free(text);
    return true;
  };
  environment_->setPlatform(std::move(platform));
#endif
  if (vm_.valid() && vm_.isInProcess()) {
    const Game* game = vm_.game();
    LuauEnvironment::GameHooks hooks;
    hooks.getFFlag = [game](std::string_view name) -> std::optional<std::string> {
      return game->fflags().getValue(name);
    };
    hooks.setFFlag = [game](std::string_view name, std::string_view value) -> bool {
      return game->fflags().setValue(name, value);
    };
    hooks.getFrameDelay = [game]() -> std::optional<double> {
      auto scheduler = game->scheduler();
      if (!scheduler) return std::nullopt;
      return scheduler->frameDelaySeconds();
    };
    hooks.setFrameDelay = [game](double seconds) -> bool {
      auto scheduler = game->scheduler();
      if (!scheduler) return false;
      return scheduler->setFrameDelaySeconds(seconds);
    };
    environment_->setGameHooks(std::move(hooks));
  }
  struct InstallContext {
    LuauEnvironment* environment = nullptr;
    void* globalState = nullptr;
    bool ok = false;
    std::string reason;
  } context{environment_.get(), globalState};
  const auto runInstall = [](LuauVm::State* state, void* ud) {
    (void)state;
    auto* ctx = static_cast<InstallContext*>(ud);
    ctx->ok = ctx->environment->install(ctx->globalState, &ctx->reason);
  };
  if (vm_.api().rawrunprotected && vm_.api().gettop && vm_.api().settop) {
    // Installing the environment writes into engine tables (the real debug
    // table is readonly, for example). A Lua error raised there would longjmp
    // out of the postresume hook and wedge the dispatcher, so run the install
    // under a protected call and surface the error as a normal failure.
    auto* L = static_cast<LuauVm::State*>(globalState);
    const int top = vm_.api().gettop(L);
    using ProtectedFunction = void (*)(LuauVm::State*, void*);
    using RawRunProtected = int (*)(LuauVm::State*, ProtectedFunction, void*);
    auto runProtected = reinterpret_cast<RawRunProtected>(vm_.api().rawrunprotected);
    const int status = runProtected(L, +runInstall, &context);
    if (status != 0) {
      std::string message = "failed to install the executor environment";
      if (vm_.api().tolstring) {
        const char* text = vm_.api().tolstring(L, -1, nullptr);
        if (text && *text) message = text;
      }
      vm_.api().settop(L, top);
      if (reason) *reason = message;
      return false;
    }
    if (reason && !context.ok) *reason = context.reason;
    if (context.ok && !runnerInstalled_) {
      runnerInstalled_ = installRunner(vm_, *environment_, opcodeMap_, globalState);
    }
    return context.ok;
  }
  const bool installed = environment_->install(globalState, reason);
  if (installed && !runnerInstalled_) {
    runnerInstalled_ = installRunner(vm_, *environment_, opcodeMap_, globalState);
  }
  return installed;
}

std::string_view InProcessVmBackend::preparePayload(std::string_view payload, std::string* error) {
  if (looksLikeLuauBytecode(payload)) return payload;
  LuauCompileResult result = compileLuauSource(payload, 1, 2);
  if (!result.ok) {
    if (error) *error = result.error;
    return {};
  }
  preparedBytecode_ = std::move(result.bytecode);
  return preparedBytecode_;
}

int InProcessVmBackend::load(void* thread, std::string_view chunkName, std::string_view source) {
  if (!thread || !vm_.api().load) return 3;
  const std::string name(chunkName);
  std::string compiled;
  std::string_view chunk = source;
  if (!looksLikeLuauBytecode(source)) {
    // The client ships no Luau compiler, so source text is compiled here with
    // the vendored release/751 compiler and then encoded for the build.
    // Baseline optimization with full debug info (line numbers and names) so
    // debug.info / getupvalue / debug.getconstants behave like Roblox-compiled
    // scripts (constant locals are folded, as in the Roblox compiler).
    LuauCompileResult result = compileLuauSource(source, 1, 2);
    if (!result.ok) {
      if (vm_.api().pushstring) {
        vm_.api().pushstring(static_cast<LuauVm::State*>(thread), result.error.c_str());
        return 1;
      }
      return 3;
    }
    compiled = std::move(result.bytecode);
    chunk = compiled;
  }
  if (!opcodeMap_ || !opcodeMap_->valid()) {
    // Standard-numbered opcodes would be remapped a second time by the
    // build's loader and land on null interpreter handlers.
    if (vm_.api().pushstring) {
      vm_.api().pushstring(static_cast<LuauVm::State*>(thread),
                           "unitedone: opcode map not loaded (POST /opcodes/load first)");
      return 1;
    }
    return 3;
  }
  auto encoded = encodeBytecodeForBuild(chunk, *opcodeMap_);
  if (!encoded) {
    if (vm_.api().pushstring) {
      vm_.api().pushstring(static_cast<LuauVm::State*>(thread),
                           "unitedone: chunk is not parseable Luau bytecode");
      return 1;
    }
    return 3;
  }
  const int status = vm_.api().load(static_cast<LuauVm::State*>(thread), name.c_str(),
                                    encoded->data(), encoded->size(), 0);
  if (status == 0 && environment_) {
    auto* state = static_cast<LuauVm::State*>(thread);
    if (vm_.api().topointer) {
      void* closure = const_cast<void*>(vm_.api().topointer(state, -1));
      environment_->registerClosure(closure);
      environment_->grantProtoCapabilities(closure);
    }
    environment_->applyGlobalEnvironment(state);
    environment_->pumpEvents(thread);
  }
  return status;
}

int InProcessVmBackend::resume(void* thread, void* from, int argCount) {
  if (!thread) return 2;
  // Run the thread in its own security context (identity + capabilities), the
  // same way Roblox's script scheduler pushes the thread context around
  // lua_resume; the caller's context is restored when the call returns.
  alignas(16) unsigned char snapshot[0x40] = {};
  const bool entered = environment_ && environment_->enterThreadContext(thread, snapshot);
  int status = 2;
  // Hand the loaded chunk to the game's scheduler through task.spawn when the
  // runner is available: the script then runs on a scheduler-owned thread, so
  // task.wait yields back to the game (the frame keeps rendering) and the
  // scheduler resumes it later. Resuming the thread ourselves would drop it at
  // its first yield and block the VM thread for its whole run.
  if (environment_ && environment_->spawnChunk(thread)) {
    status = 0;
  } else {
    // No spawned thread started the chunk: run it on the executor thread now.
    // Consuming the runner keeps a queued task.defer thread from running the
    // script a second time.
    if (environment_) environment_->consumeRunner();
    if (vm_.api().pcall) {
      // Prefer lua_pcall (the loaded closure sits on top of the thread stack);
      // fall back to lua_resume when a build only provides that entry point.
      status = vm_.api().pcall(static_cast<LuauVm::State*>(thread), argCount, 0, 0);
    } else if (vm_.api().resume) {
      status = vm_.api().resume(static_cast<LuauVm::State*>(thread),
                                static_cast<LuauVm::State*>(from), argCount);
    }
  }
  lastRunnerPath_ = environment_ ? environment_->runnerPath() : "inline";
  if (entered) environment_->leaveThreadContext(snapshot);
  return status;
}

std::string InProcessVmBackend::resumeNote() const {
  if (lastRunnerPath_ == "spawn") return {};
  if (lastRunnerPath_ == "engine-spawn") return "task.spawn wrapper failed; ran it with the engine's task.spawn";
  if (lastRunnerPath_ == "defer" || lastRunnerPath_ == "engine-defer")
    return "task.spawn did not start it; queued with task.defer";
  return "task library unavailable; ran the script inline";
}

namespace {

constexpr int kGlobalsIndexProbe = -10002;
constexpr const char* kGenvKeyProbe = "__unitedone_genv";

std::atomic<int> g_probeMarks{0};

int u1ProbeMark(LuauVm::State* L) {
  (void)L;
  g_probeMarks.fetch_add(1);
  return 0;
}

std::string hexBytes(const void* data, size_t count) {
  static const char* kHex = "0123456789abcdef";
  std::string out;
  const unsigned char* bytes = static_cast<const unsigned char*>(data);
  for (size_t i = 0; i < count; ++i) {
    out.push_back(kHex[bytes[i] >> 4]);
    out.push_back(kHex[bytes[i] & 0xF]);
  }
  return out;
}

void* readPointer(void* base, size_t offset) {
  void* value = nullptr;
  std::memcpy(&value, static_cast<char*>(base) + offset, sizeof(value));
  return value;
}

}  // namespace

std::string InProcessVmBackend::probe(void* from) {
  if (!environment_ || !vm_.valid()) return "probe: no environment";
  const LuauVm::Api& api = vm_.api();
  void* global = globalState();
  if (!global || (!api.pcall && !api.resume) || !api.pushcclosurek || !api.settop) {
    return "probe: missing api";
  }
  void* thread = newThread(global, from);
  if (!thread) return "probe: newThread failed";
  auto* L = static_cast<LuauVm::State*>(thread);
  std::string out;
  const struct {
    const char* name;
    const char* source;
  } tests[] = {
      {"wrapped_spawn_C",
       "local mark = ...; local ok, err = pcall(function() task.spawn(mark) end); "
       "return 'ok=' .. tostring(ok) .. ' err=' .. tostring(err)"},
      {"real_spawn_C",
       "local mark = ...; local t = getrenv().task.spawn; local ok, err = pcall(function() t(mark) "
       "end); return 'ok=' .. tostring(ok) .. ' err=' .. tostring(err)"},
      {"wrapped_spawn_Lua",
       "local mark = ...; local ok, err = pcall(function() task.spawn(function() mark() end) end); "
       "return 'ok=' .. tostring(ok) .. ' err=' .. tostring(err)"},
      {"real_spawn_Lua",
       "local mark = ...; local t = getrenv().task.spawn; local ok, err = "
       "pcall(function() t(function() mark() end) end); return 'ok=' .. tostring(ok) .. ' err=' .. "
       "tostring(err)"},
      {"wrapped_defer_C",
       "local mark = ...; local ok, err = pcall(function() task.defer(mark) end); "
       "return 'ok=' .. tostring(ok) .. ' err=' .. tostring(err)"},
      {"real_defer_C",
       "local mark = ...; local t = getrenv().task.defer; local ok, err = pcall(function() t(mark) "
       "end); return 'ok=' .. tostring(ok) .. ' err=' .. tostring(err)"},
      {"coroutine_resume",
       "local mark = ...; local co = coroutine.create(mark); local a, b = coroutine.resume(co); "
       "return 'a=' .. tostring(a) .. ' b=' .. tostring(b)"},
      {"identity",
       "return 'id=' .. tostring(getthreadidentity()) .. ' caller=' .. tostring(checkcaller()) .. "
       "' spawn_type=' .. tostring(type(getrenv().task.spawn))"},
      {"runner_direct",
       "local mark = ...; local r = getgenv().__unitedone_runner; "
       "return 'type=' .. tostring(type(r)) .. ' begin=' .. tostring(type(__unitedone_runner_begin)) "
       ".. ' ok=' .. tostring(pcall(r, mark))"},
      {"spawn_runner",
       "local mark = ...; local r = getgenv().__unitedone_runner; "
       "local ok, err = pcall(function() task.spawn(r, mark) end); "
       "return 'ok=' .. tostring(ok) .. ' err=' .. tostring(err)"},
      {"spawn_runner_real",
       "local mark = ...; local r = getgenv().__unitedone_runner; local t = getrenv().task.spawn; "
       "local ok, err = pcall(function() t(r, mark) end); "
       "return 'ok=' .. tostring(ok) .. ' err=' .. tostring(err)"},
      {"http_get_async",
       "local url = 'https://raw.githubusercontent.com/EdgeIY/infiniteyield/master/README.md'; "
       "local t0 = os.clock(); "
       "local ok, body = pcall(function() return game:HttpGet(url) end); "
       "rconsoleprint(string.format('[probe] http_get_async ok=%s len=%s dt=%.2f', tostring(ok), "
       "tostring(ok and #body or body), os.clock() - t0)); "
       "return 'done'"},
      {"request_async",
       "local t0 = os.clock(); "
       "local ok, res = pcall(request, {Url = 'https://httpbin.org/user-agent', Method = 'GET'}); "
       "rconsoleprint(string.format('[probe] request_async ok=%s status=%s dt=%.2f', tostring(ok), "
       "tostring(ok and res.StatusCode or res), os.clock() - t0)); "
       "return 'done'"},
  };
  for (const auto& test : tests) {
    const int before = g_probeMarks.load();
    const bool runnerTest = std::strstr(test.name, "runner") != nullptr;
    if (runnerTest) environment_->armRunner();
    const int loadStatus = load(thread, "=probe", test.source);
    if (loadStatus != 0) {
      out += std::string(test.name) + ": load=" + std::to_string(loadStatus) + " " +
             lastError(thread) + "\n";
      continue;
    }
    api.pushcclosurek(L, u1ProbeMark, "mark", 0, nullptr);
    int status = -1;
    if (api.pcall) {
      status = api.pcall(L, 1, 1, 0);
    } else if (api.resume) {
      status = api.resume(L, nullptr, 1);
    }
    std::string value;
    if (status == 0 && api.tolstring && api.gettop && api.gettop(L) > 0) {
      size_t length = 0;
      const char* text = api.tolstring(L, -1, &length);
      if (text) value.assign(text, length);
    } else {
      value = "ERR " + lastError(thread);
    }
    out += std::string(test.name) + ": " + value + " marks+" +
           std::to_string(g_probeMarks.load() - before) + "\n";
    api.settop(L, 0);
  }
  // Calling task.spawn from C++ (the way spawnChunk hands off the runner).
  {
    const int before = g_probeMarks.load();
    api.getfield(L, kGlobalsIndexProbe, kGenvKeyProbe);
    api.getfield(L, -1, "task");
    api.getfield(L, -1, "spawn");
    api.pushcclosurek(L, u1ProbeMark, "mark", 0, nullptr);
    api.call(L, 1, 0);
    api.settop(L, 0);
    out += "c_call_wrapped_spawn_C: marks+" + std::to_string(g_probeMarks.load() - before) + "\n";
  }
  {
    const int before = g_probeMarks.load();
    api.getfield(L, kGlobalsIndexProbe, "task");
    api.getfield(L, -1, "spawn");
    api.pushcclosurek(L, u1ProbeMark, "mark", 0, nullptr);
    api.call(L, 1, 0);
    api.settop(L, 0);
    out += "c_call_real_spawn_C: marks+" + std::to_string(g_probeMarks.load() - before) + "\n";
  }
  {
    const int before = g_probeMarks.load();
    api.getfield(L, kGlobalsIndexProbe, kGenvKeyProbe);
    api.getfield(L, -1, "__unitedone_runner");
    api.pushcclosurek(L, u1ProbeMark, "mark", 0, nullptr);
    environment_->armRunner();
    api.call(L, 1, 0);
    api.settop(L, 0);
    out += "c_call_runner_C: marks+" + std::to_string(g_probeMarks.load() - before) + " runner=" +
           (environment_->runnerStarted() ? "started" : "not-started") + " path=" +
           environment_->runnerPath() + "\n";
  }
  // Thread data of the executor thread vs the resuming game thread.
  const LuauVm::Layout& layout = environment_->layout();
  auto dumpThreadData = [&](const char* label, void* state) -> void {
    if (!state) {
      out += std::string(label) + "=null\n";
      return;
    }
    void* data = readPointer(state, layout.stateThreadData);
    if (!data) {
      out += std::string(label) + "=no-thread-data\n";
      return;
    }
    out += std::string(label) + "=" + hexBytes(data, 0x90) + "\n";
  };
  dumpThreadData("td_exec", thread);
  dumpThreadData("td_from", from);
  dumpThreadData("td_global", global);
  return out;
}

void InProcessVmBackend::tick() {
  if (!environment_) return;
  environment_->tickHttp();
  environment_->tickDeferredRunner();
}

std::string InProcessVmBackend::lastError(void* thread) {
  if (!thread || !vm_.api().tolstring) return {};
  const char* message =
      vm_.api().tolstring(static_cast<LuauVm::State*>(thread), -1, nullptr);
  return message ? std::string(message) : std::string();
}

std::optional<uintptr_t> InProcessVmBackend::dispatchSlot(void* globalState) {
  if (!globalState) return std::nullopt;
  const uint64_t offset = vm_.postResumeOffset();
  if (offset == 0) return std::nullopt;
  return vm_.writableSlot(static_cast<LuauVm::State*>(globalState), offset);
}

ScriptEngine::ScriptEngine(std::unique_ptr<VmBackend> backend) : backend_(std::move(backend)) {}

ScriptEngine::~ScriptEngine() = default;

bool ScriptEngine::ensureDispatcher() {
  if (dispatcher_) return true;
  if (!backend_) return false;
  dispatcher_ = std::make_unique<VmThreadDispatcher>(
      [this](const DispatchRequest& request, void* fromThread) {
        Result<ExecutionResult> result = executeOnThread(request, fromThread);
        if (result) return result.value();
        ExecutionResult failed;
        failed.chunkName = request.chunkName;
        failed.success = false;
        failed.status = -1;
        failed.message = result.error().message;
        return failed;
      });
  dispatcher_->setTick([this] {
    if (backend_) backend_->tick();
  });
  return true;
}

bool ScriptEngine::dispatchInstalled() const {
  return dispatcher_ && dispatcher_->installed();
}

void ScriptEngine::onVmPostResume(void* thread) {
  if (dispatcher_) dispatcher_->onPostResume(thread);
}

Result<ExecutionResult> ScriptEngine::executeBytecode(std::string_view bytecode,
                                                      std::string_view chunkName) {
  return run(bytecode, chunkName);
}

Result<ExecutionResult> ScriptEngine::execute(std::string_view source,
                                              std::string_view chunkName) {
  return run(source, chunkName);
}

Result<ExecutionResult> ScriptEngine::run(std::string_view payload, std::string_view chunkName) {
  if (!backend_) {
    return Result<ExecutionResult>::failure(kUnsupported, "no VM backend configured");
  }
  std::string reason;
  if (!backend_->available(reason)) {
    return Result<ExecutionResult>::failure(kUnsupported,
                                            reason.empty() ? "VM backend unavailable" : reason);
  }
  void* global = backend_->globalState();
  if (!global) {
    return Result<ExecutionResult>::failure(
        kExecutionError,
        "global Lua state is not available; add \"ScriptContext.GlobalState\" (field offset) "
        "to the runtime offset set");
  }
  // Compile source here, on the caller's thread, instead of on the game's
  // script thread inside the post-resume hook: a large script (a hub loader
  // or Infinite Yield) would otherwise stall the game's Lua for the whole
  // compilation, freezing touch input and making concurrent requests time out.
  std::string payloadError;
  std::string_view prepared = backend_->preparePayload(payload, &payloadError);
  if (!payloadError.empty()) {
    ExecutionResult failed;
    failed.chunkName = std::string(chunkName);
    failed.success = false;
    failed.status = 1;
    failed.message = payloadError;
    return Result<ExecutionResult>(failed);
  }
  DispatchRequest request{std::string(chunkName), std::string(prepared)};
  if (auto slot = backend_->dispatchSlot(global)) {
    if (ensureDispatcher() && dispatcher_->install(*slot)) {
      ExecutionResult dispatched;
      if (dispatcher_->submit(request, dispatched, dispatchTimeoutMs_)) {
        return Result<ExecutionResult>(dispatched);
      }
      return Result<ExecutionResult>::failure(
          kExecutionError,
          "timed out waiting for the game's script thread (the game's scripts are idle; join an "
          "experience and try again)");
    }
  }
  return executeOnThread(request, nullptr);
}

Result<ExecutionResult> ScriptEngine::probe() {
  if (!backend_) return Result<ExecutionResult>::failure(kUnsupported, "no VM backend configured");
  std::string reason;
  if (!backend_->available(reason)) {
    return Result<ExecutionResult>::failure(kUnsupported, reason.empty() ? "VM backend unavailable"
                                                                         : reason);
  }
  void* global = backend_->globalState();
  if (!global) return Result<ExecutionResult>::failure(kExecutionError, "no global Lua state");
  DispatchRequest request{"=__u1probe", std::string()};
  if (auto slot = backend_->dispatchSlot(global)) {
    if (ensureDispatcher() && dispatcher_->install(*slot)) {
      ExecutionResult dispatched;
      if (dispatcher_->submit(request, dispatched, dispatchTimeoutMs_)) {
        return Result<ExecutionResult>(dispatched);
      }
      return Result<ExecutionResult>::failure(
          kExecutionError, "timed out waiting for the game's script thread");
    }
  }
  return executeOnThread(request, nullptr);
}

Result<ExecutionResult> ScriptEngine::executeOnThread(const DispatchRequest& request,
                                                      void* fromThread) {
  ExecutionResult result;
  result.chunkName = request.chunkName;
  void* global = backend_->globalState();
  if (!global) {
    return Result<ExecutionResult>::failure(
        kExecutionError,
        "global Lua state is not available; add \"ScriptContext.GlobalState\" (field offset) "
        "to the runtime offset set");
  }
  std::string prepareReason;
  if (!backend_->prepare(global, &prepareReason)) {
    return Result<ExecutionResult>::failure(
        kExecutionError,
        prepareReason.empty() ? "failed to install the executor environment" : prepareReason);
  }
  if (request.chunkName == "=__u1probe") {
    ExecutionResult probeResult;
    probeResult.chunkName = request.chunkName;
    probeResult.success = true;
    probeResult.status = 0;
    probeResult.message = backend_->probe(fromThread);
    return Result<ExecutionResult>(probeResult);
  }
  void* thread = backend_->newThread(global, fromThread);
  if (!thread) {
    return Result<ExecutionResult>::failure(kExecutionError, "lua_newthread failed");
  }
  const int loadStatus = backend_->load(thread, request.chunkName, request.payload);
  if (loadStatus != 0) {
    result.status = loadStatus;
    result.success = false;
    result.message = backend_->lastError(thread);
    return Result<ExecutionResult>(result);
  }
  const int status = backend_->resume(thread, fromThread, 0);
  result.status = status;
  if (status == 0) {
    result.success = true;
    result.message = backend_->resumeNote();
  } else if (status == 1) {
    result.success = true;
    result.yielded = true;
    result.message = "script yielded";
  } else {
    result.success = false;
    result.message = backend_->lastError(thread);
  }
  return Result<ExecutionResult>(result);
}

}  // namespace unitedone::executor
