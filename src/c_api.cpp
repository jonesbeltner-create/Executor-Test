#include "unitedone/c_api.h"

#if defined(__APPLE__) || defined(__ANDROID__)
extern "C" char* u1_platform_console_log(void);
extern "C" void u1_platform_http_free(char* text);
#endif

#include <cstring>
#include <fstream>
#include <sstream>
#include <memory>
#include <string>
#include <vector>

#include "unitedone/game.hpp"
#include "unitedone/json.hpp"
#include "unitedone/local_server.hpp"
#include "unitedone/offsets.hpp"
#include "unitedone/process.hpp"
#include "unitedone/self_process.hpp"
#include "unitedone/bytecode.hpp"
#include "unitedone/executor/environment.hpp"
#include "unitedone/executor/script_engine.hpp"

struct u1_context {
  unitedone::OffsetTable offsets = unitedone::OffsetTable::builtinPc();
  std::unique_ptr<unitedone::Process> process;
  std::unique_ptr<unitedone::Game> game;
  std::unique_ptr<unitedone::executor::ScriptEngine> engine;
  unitedone::executor::Environment environment;
  std::string lastError;
  std::string offsetsJsonCache;
  std::unique_ptr<unitedone::LocalHttpServer> server;
  std::string serverToken;
  std::string logFilePath;
  std::optional<unitedone::OpcodeMap> opcodeMap;
};

namespace {

using namespace unitedone;

int fail(u1_context* ctx, int code, const std::string& message) {
  if (ctx) ctx->lastError = message;
  return -code;
}

int fail(u1_context* ctx, const Error& error) {
  return fail(ctx, error.code == kOk ? kInvalidArgument : error.code, error.message);
}

void clearError(u1_context* ctx) {
  if (ctx) ctx->lastError.clear();
}

int copyOut(u1_context* ctx, const std::string& text, char* out, int outSize) {
  const int required = static_cast<int>(text.size()) + 1;
  if (!out || outSize < required) {
    if (out && outSize > 0) out[0] = '\0';
    return required;
  }
  std::memcpy(out, text.data(), text.size());
  out[text.size()] = '\0';
  return U1_OK;
}

void resetAttachment(u1_context* ctx) {
  ctx->engine.reset();
  ctx->game.reset();
  ctx->process.reset();
}

int attachGame(u1_context* ctx, std::unique_ptr<Process> process) {
  if (!ctx) return -kInvalidArgument;
  resetAttachment(ctx);
  auto game = Game::attach(*process, ctx->offsets);
  if (!game) return fail(ctx, game.error());
  ctx->process = std::move(process);
  ctx->game = std::make_unique<Game>(std::move(game.value()));
  clearError(ctx);
  return U1_OK;
}


LocalHttpResponse jsonReply(int status, const Json& document) {
  LocalHttpResponse response;
  response.status = status;
  response.contentType = "application/json";
  response.body = document.dump(2);
  return response;
}

LocalHttpResponse errorReply(int status, const std::string& message) {
  Json document = Json::object();
  document.set("ok", Json(false));
  document.set("error", Json(message));
  return jsonReply(status, document);
}

bool queryContainsToken(const std::string& query, const std::string& token) {
  if (token.empty()) return true;
  size_t start = 0;
  while (start <= query.size()) {
    const size_t end = query.find('&', start);
    const std::string pair = query.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (pair == "token=" + token) return true;
    if (end == std::string::npos) break;
    start = end + 1;
  }
  return false;
}

bool authorized(const u1_context* ctx, const LocalHttpRequest& request) {
  if (ctx->serverToken.empty()) return true;
  auto header = request.headers.find("x-unitedone-token");
  if (header != request.headers.end() && header->second == ctx->serverToken) return true;
  return queryContainsToken(request.query, ctx->serverToken);
}

const char* kConsolePage = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>UnitedOne Mobile Test Console</title>
<style>
body{font-family:-apple-system,system-ui,sans-serif;margin:0;background:#0b0d12;color:#e6e9ef;padding:16px}
h1{font-size:20px;margin:0 0 4px}p{color:#9aa3b2;margin:0 0 14px;font-size:13px}
section{background:#141822;border:1px solid #232a38;border-radius:10px;padding:12px;margin-bottom:12px}
h2{font-size:14px;margin:0 0 8px;color:#8ab4ff}
button{background:#2f6fed;color:#fff;border:0;border-radius:8px;padding:9px 14px;font-size:14px;margin:2px 2px 2px 0}
button.secondary{background:#2a3142}
textarea,input{width:100%;box-sizing:border-box;background:#0b0d12;color:#e6e9ef;border:1px solid #2a3142;border-radius:8px;padding:8px;font:13px ui-monospace,Menlo,monospace}
textarea{min-height:100px}
pre{background:#0b0d12;border:1px solid #2a3142;border-radius:8px;padding:8px;overflow:auto;max-height:220px;font-size:12px;white-space:pre-wrap;word-break:break-word}
.row{display:flex;gap:8px;flex-wrap:wrap;align-items:center}
</style></head><body>
<h1>UnitedOne Mobile Test Console</h1>
<p>Runs inside Roblox on this device only (127.0.0.1).</p>
<section><h2>0. Token &amp; status</h2>
<input id="token" value="unitedone" autocomplete="off">
<div class="row" style="margin-top:8px"><button onclick="refresh()">Refresh status</button><button class="secondary" onclick="copyText('status', this)">Copy status</button><button class="secondary" onclick="loadLog()">Open log</button></div>
<pre id="status">loading...</pre></section>
<section><h2>1. Offset set</h2>
<p>Paste the offset set for this Roblox build (platform "ios", module "RobloxPlayer"), then load it before attaching.</p>
<textarea id="offsets" placeholder='{"schema":"unitedone.offsets/1","platform":"ios","module":"RobloxPlayer","entries":{...}}'></textarea>
<div class="row" style="margin-top:8px"><button onclick="loadOffsets()">Load offsets</button><button class="secondary" onclick="copyText('offsetsOut', this)">Copy result</button></div>
<pre id="offsetsOut"></pre></section>
<section><h2>2. Attach &amp; diagnostics</h2>
<div class="row"><button onclick="attach()">Attach in-process</button><button class="secondary" onclick="diagnose()">Run diagnostics</button><button class="secondary" onclick="copyText('diag', this)">Copy diagnostics</button></div>
<pre id="diag"></pre></section>
<section><h2>3. Execute Luau</h2>
<textarea id="script">print("hello from UnitedOne")</textarea>
<div class="row" style="margin-top:8px"><button onclick="run()">Execute</button><button class="secondary" onclick="copyText('execOut', this)">Copy output</button></div>
<pre id="execOut"></pre></section>
<section><h2>4. Log</h2><pre id="logOut">Tap "Open log" above.</pre></section>
<script>
const tokenEl = document.getElementById('token');
function show(id, value) { document.getElementById(id).textContent = typeof value === 'string' ? value : JSON.stringify(value, null, 2); }
async function api(path, options) {
  const response = await fetch(path, options || {});
  const text = await response.text();
  try { return JSON.parse(text); } catch (e) { return {status: response.status, body: text}; }
}
function authHeaders() { return {'X-UnitedOne-Token': tokenEl.value, 'Content-Type': 'text/plain'}; }
async function refresh() { try { show('status', await api('/status')); } catch (e) { show('status', String(e)); } }
async function loadOffsets() {
  const result = await api('/load-offsets', {method: 'POST', headers: authHeaders(), body: document.getElementById('offsets').value});
  show('offsetsOut', result); refresh();
}
async function attach() {
  show('diag', await api('/attach', {method: 'POST', headers: authHeaders()})); refresh();
}
async function diagnose() { show('diag', await api('/diagnostics')); }
async function run() {
  show('execOut', await api('/execute', {method: 'POST', headers: authHeaders(), body: document.getElementById('script').value}));
}
async function loadLog() {
  try { const response = await fetch('/log'); show('logOut', await response.text()); } catch (e) { show('logOut', String(e)); }
}
async function copyText(id, button) {
  const text = document.getElementById(id).textContent;
  let copied = false;
  try { await navigator.clipboard.writeText(text); copied = true; } catch (e) {}
  if (!copied) {
    const range = document.createRange();
    range.selectNodeContents(document.getElementById(id));
    const selection = window.getSelection();
    selection.removeAllRanges();
    selection.addRange(range);
    try { copied = document.execCommand('copy'); } catch (e) {}
  }
  if (button) {
    const original = button.textContent;
    button.textContent = copied ? 'Copied!' : 'Select & copy';
    setTimeout(function () { button.textContent = original; }, 1400);
  }
}
refresh(); setInterval(refresh, 4000);
</script></body></html>
)HTML";

std::string toHex(std::string_view bytes) {
  static const char kDigits[] = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2);
  for (unsigned char byte : bytes) {
    out.push_back(kDigits[byte >> 4]);
    out.push_back(kDigits[byte & 0x0F]);
  }
  return out;
}

LocalHttpResponse handleServerRequest(u1_context* ctx, const LocalHttpRequest& request) {
  if (request.method == "GET" && request.path == "/") {
    LocalHttpResponse response;
    response.status = 200;
    response.contentType = "text/html; charset=utf-8";
    response.body = kConsolePage;
    return response;
  }
  if (request.method == "GET" && request.path == "/status") {
    Json document = Json::object();
    document.set("ok", Json(true));
    document.set("api_version", Json(U1_API_VERSION));
    document.set("attached", Json(u1_is_attached(ctx) != 0));
    document.set("platform", Json(std::string(platformName(hostPlatform()))));
    document.set("offset_platform", Json(ctx->offsets.platform()));
    document.set("module", Json(ctx->offsets.moduleName()));
    document.set("channel", Json(ctx->offsets.channel()));
    document.set("hash", Json(ctx->offsets.hash()));
    document.set("offset_count", Json(static_cast<uint64_t>(ctx->offsets.size())));
    document.set("main_base", Json(static_cast<uint64_t>(u1_main_base(ctx))));
    document.set("hyperion_base", Json(static_cast<uint64_t>(u1_hyperion_base(ctx))));
    document.set("data_model", Json(static_cast<uint64_t>(u1_datamodel(ctx))));
    document.set("script_context", Json(static_cast<uint64_t>(u1_script_context(ctx))));
    int ok = 0;
    const int64_t place = u1_place_id(ctx, &ok);
    document.set("place_id", ok ? Json(place) : Json(nullptr));
    const int loaded = u1_game_loaded(ctx, &ok);
    document.set("game_loaded", ok ? Json(loaded != 0) : Json(nullptr));
    document.set("identity", Json(static_cast<int64_t>(u1_get_identity(ctx))));
    document.set("server_port", Json(static_cast<int64_t>(u1_server_port(ctx))));
    return jsonReply(200, document);
  }
  if (request.method == "GET" && request.path == "/offsets") {
    return jsonReply(200, ctx->offsets.toJsonValue());
  }
  if (request.method == "GET" && request.path == "/log") {
    if (ctx->logFilePath.empty()) return errorReply(404, "no log file configured");
    std::ifstream stream(ctx->logFilePath, std::ios::binary);
    if (!stream) return errorReply(404, "log file not available yet");
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    LocalHttpResponse response;
    response.status = 200;
    response.contentType = "text/plain; charset=utf-8";
    response.body = buffer.str();
    return response;
  }
  if (request.method == "GET" && request.path == "/diagnostics") {
    if (!ctx->game) return errorReply(409, "not attached");
    return jsonReply(200, ctx->game->runSelfTest().toJson());
  }
#if defined(__APPLE__) || defined(__ANDROID__)
  if (request.method == "GET" && request.path == "/console") {
    char* text = u1_platform_console_log();
    std::string body = text ? std::string(text) : std::string();
    if (text) u1_platform_http_free(text);
    LocalHttpResponse response;
    response.status = 200;
    response.contentType = "text/plain; charset=utf-8";
    response.body = body;
    return response;
  }
#endif
  if (request.method == "GET" && request.path == "/modules") {
    Json document = Json::object();
    document.set("ok", Json(true));
    Json modules = Json::array();
    for (const ModuleInfo& module : listLoadedModules()) {
      Json item = Json::object();
      item.set("name", Json(module.name));
      item.set("path", Json(module.path));
      item.set("base", Json(static_cast<uint64_t>(module.base)));
      item.set("size", Json(static_cast<uint64_t>(module.size)));
      modules.push(std::move(item));
    }
    document.set("modules", std::move(modules));
    return jsonReply(200, document);
  }
  if (request.method == "POST" && request.path == "/detach") {
    if (!authorized(ctx, request)) return errorReply(401, "missing or invalid X-UnitedOne-Token");
    resetAttachment(ctx);
    Json document = Json::object();
    document.set("ok", Json(true));
    return jsonReply(200, document);
  }
  if (request.method == "POST" && request.path == "/memory/read") {
    if (!authorized(ctx, request)) return errorReply(401, "missing or invalid X-UnitedOne-Token");
    if (!ctx->process) return errorReply(409, "not attached");
    auto parsed = Json::parse(request.body);
    if (!parsed || !parsed.value().isObject()) {
      return errorReply(400, "body must be a JSON object with 'address' and 'size'");
    }
    const Json* addressValue = parsed.value().find("address");
    const Json* sizeValue = parsed.value().find("size");
    if (!addressValue || !addressValue->isNumber() || !addressValue->isInteger() || !sizeValue ||
        !sizeValue->isNumber() || !sizeValue->isInteger()) {
      return errorReply(400, "'address' and 'size' must be integers");
    }
    const uint64_t address = addressValue->asUint();
    const uint64_t size = sizeValue->asUint();
    if (size == 0 || size > 1024 * 1024) {
      return errorReply(400, "'size' must be between 1 and 1048576 bytes");
    }
    std::string bytes(static_cast<size_t>(size), '\0');
    if (!ctx->process->readMemory(static_cast<uintptr_t>(address), bytes.data(), bytes.size())) {
      return errorReply(422, "memory read failed (address not readable)");
    }
    Json document = Json::object();
    document.set("ok", Json(true));
    document.set("address", Json(address));
    document.set("size", Json(size));
    document.set("hex", Json(toHex(bytes)));
    return jsonReply(200, document);
  }
  if (request.method == "POST" && request.path == "/load-offsets") {
    if (!authorized(ctx, request)) return errorReply(401, "missing or invalid X-UnitedOne-Token");
    const int rc = u1_load_offsets_json(ctx, request.body.c_str());
    if (rc != 0) return errorReply(400, u1_last_error(ctx));
    Json document = Json::object();
    document.set("ok", Json(true));
    document.set("platform", Json(ctx->offsets.platform()));
    document.set("module", Json(ctx->offsets.moduleName()));
    document.set("offset_count", Json(static_cast<uint64_t>(ctx->offsets.size())));
    return jsonReply(200, document);
  }
  if (request.method == "POST" && request.path == "/attach") {
    if (!authorized(ctx, request)) return errorReply(401, "missing or invalid X-UnitedOne-Token");
    const int rc = u1_attach_self(ctx);
    if (rc != 0) return errorReply(409, u1_last_error(ctx));
    Json document = Json::object();
    document.set("ok", Json(true));
    document.set("data_model", Json(static_cast<uint64_t>(u1_datamodel(ctx))));
    int ok = 0;
    const int64_t place = u1_place_id(ctx, &ok);
    document.set("place_id", ok ? Json(place) : Json(nullptr));
    return jsonReply(200, document);
  }
  if (request.method == "GET" && request.path == "/opcodes") {
    Json document = Json::object();
    const bool loaded = ctx->opcodeMap.has_value() && ctx->opcodeMap->valid();
    document.set("ok", Json(true));
    document.set("loaded", Json(loaded));
    if (loaded) {
      document.set("identity", Json(ctx->opcodeMap->isIdentity()));
      Json map = Json::array();
      for (int standard = 0; standard < OpcodeMap::kOpcodeCount; ++standard) {
        map.push(Json(static_cast<int>(ctx->opcodeMap->encode(static_cast<uint8_t>(standard)))));
      }
      document.set("standard_to_wire", std::move(map));
    }
    return jsonReply(200, document);
  }
  if (request.method == "POST" && request.path == "/opcodes/load") {
    if (!authorized(ctx, request)) return errorReply(401, "missing or invalid X-UnitedOne-Token");
    const int rc = u1_opcode_map_load(ctx);
    if (rc != 0) return errorReply(409, u1_last_error(ctx));
    Json document = Json::object();
    document.set("ok", Json(true));
    document.set("identity", Json(ctx->opcodeMap && ctx->opcodeMap->isIdentity()));
    return jsonReply(200, document);
  }
  if (request.method == "POST" && request.path == "/bytecode/encode") {
    if (!authorized(ctx, request)) return errorReply(401, "missing or invalid X-UnitedOne-Token");
    if (!ctx->opcodeMap || !ctx->opcodeMap->valid()) {
      return errorReply(409, "no opcode map loaded; POST /opcodes/load first");
    }
    auto encoded = encodeBytecodeForBuild(request.body, *ctx->opcodeMap);
    if (!encoded) return errorReply(400, "body is not parseable Luau bytecode");
    auto image = parseLuauBytecode(request.body);
    Json document = Json::object();
    document.set("ok", Json(true));
    document.set("version", Json(static_cast<int>(image->version)));
    document.set("types_version", Json(static_cast<int>(image->typesVersion)));
    document.set("protos", Json(static_cast<uint64_t>(image->protos.size())));
    document.set("size", Json(static_cast<uint64_t>(encoded->size())));
    document.set("hex", Json(toHex(*encoded)));
    return jsonReply(200, document);
  }
  if (request.method == "POST" && request.path == "/execute-bytecode") {
    if (!authorized(ctx, request)) return errorReply(401, "missing or invalid X-UnitedOne-Token");
    char message[2048] = {0};
    const int rc = u1_execute_bytecode(ctx, request.body.data(), static_cast<int>(request.body.size()),
                                       "=unitedone", message, static_cast<int>(sizeof(message)));
    if (rc != 0) {
      Json document = Json::object();
      document.set("ok", Json(false));
      document.set("error",
                   Json(message[0] ? std::string(message) : std::string(u1_last_error(ctx))));
      return jsonReply(422, document);
    }
    Json document = Json::object();
    document.set("ok", Json(true));
    document.set("message", Json(std::string(message)));
    return jsonReply(200, document);
  }
  if (request.method == "POST" && request.path == "/probe") {
    if (!authorized(ctx, request)) return errorReply(401, "missing or invalid X-UnitedOne-Token");
    char message[4096] = {0};
    const int rc = u1_probe(ctx, message, static_cast<int>(sizeof(message)));
    if (rc != 0) {
      Json document = Json::object();
      document.set("ok", Json(false));
      document.set("error",
                   Json(message[0] ? std::string(message) : std::string(u1_last_error(ctx))));
      return jsonReply(422, document);
    }
    Json document = Json::object();
    document.set("ok", Json(true));
    document.set("message", Json(std::string(message)));
    return jsonReply(200, document);
  }
  if (request.method == "POST" && request.path == "/execute") {
    if (!authorized(ctx, request)) return errorReply(401, "missing or invalid X-UnitedOne-Token");
    // Compiled Luau chunks (luau-compile --binary) posted to /execute are routed
    // through the bytecode path so the build's opcode tables are applied.
    if (looksLikeLuauBytecode(request.body)) {
      char message[2048] = {0};
      const int rc = u1_execute_bytecode(ctx, request.body.data(),
                                         static_cast<int>(request.body.size()), "=unitedone",
                                         message, static_cast<int>(sizeof(message)));
      if (rc != 0) {
        Json document = Json::object();
        document.set("ok", Json(false));
        document.set("error",
                     Json(message[0] ? std::string(message) : std::string(u1_last_error(ctx))));
        return jsonReply(422, document);
      }
      Json document = Json::object();
      document.set("ok", Json(true));
      document.set("message", Json(std::string(message)));
      return jsonReply(200, document);
    }
    std::string source = request.body;
    std::string chunk = "=unitedone";
    if (!request.body.empty() && request.body.front() == '{') {
      auto parsed = Json::parse(request.body);
      if (parsed && parsed.value().isObject()) {
        const Json* sourceValue = parsed.value().find("source");
        if (sourceValue && sourceValue->isString()) {
          source = sourceValue->asString();
          const Json* chunkValue = parsed.value().find("chunk");
          if (chunkValue && chunkValue->isString() && !chunkValue->asString().empty()) {
            chunk = chunkValue->asString();
          }
        }
      }
    }
    char message[2048] = {0};
    const int rc = u1_execute(ctx, source.c_str(), chunk.c_str(), message,
                              static_cast<int>(sizeof(message)));
    if (rc != 0) {
      Json document = Json::object();
      document.set("ok", Json(false));
      document.set("error", Json(message[0] ? std::string(message) : std::string(u1_last_error(ctx))));
      return jsonReply(422, document);
    }
    Json document = Json::object();
    document.set("ok", Json(true));
    document.set("message", Json(std::string(message)));
    return jsonReply(200, document);
  }
  return errorReply(404, "not found");
}

}  // namespace

extern "C" {

u1_context* u1_create(void) {
  return new u1_context();
}

void u1_destroy(u1_context* ctx) {
  delete ctx;
}

int u1_api_version(void) {
  return U1_API_VERSION;
}

const char* u1_last_error(u1_context* ctx) {
  return ctx ? ctx->lastError.c_str() : "";
}

int u1_load_offsets_json(u1_context* ctx, const char* json) {
  if (!ctx || !json) return -kInvalidArgument;
  if (ctx->game) {
    return fail(ctx, kInvalidArgument, "cannot change offsets while attached; detach first");
  }
  auto status = ctx->offsets.applyJson(json);
  if (!status) return fail(ctx, status.error());
  clearError(ctx);
  return U1_OK;
}

const char* u1_offsets_json(u1_context* ctx) {
  if (!ctx) return "";
  ctx->offsetsJsonCache = ctx->offsets.toJson();
  return ctx->offsetsJsonCache.c_str();
}

int u1_offset_count(u1_context* ctx) {
  return ctx ? static_cast<int>(ctx->offsets.size()) : -kInvalidArgument;
}

int u1_has_offset(u1_context* ctx, const char* path) {
  if (!ctx || !path) return 0;
  return ctx->offsets.contains(path) ? 1 : 0;
}

uint64_t u1_offset_value(u1_context* ctx, const char* path, int* ok) {
  if (ok) *ok = 0;
  if (!ctx || !path) return 0;
  auto value = ctx->offsets.find(path);
  if (!value) return 0;
  if (ok) *ok = 1;
  return *value;
}

int u1_attach_pid(u1_context* ctx, int pid) {
  if (!ctx) return -kInvalidArgument;
  auto process = openProcess(pid);
  if (!process) return fail(ctx, process.error());
  return attachGame(ctx, std::move(process.value()));
}

int u1_attach_self(u1_context* ctx) {
  if (!ctx) return -kInvalidArgument;
  return attachGame(ctx, std::make_unique<SelfProcess>());
}

int u1_is_attached(u1_context* ctx) {
  return ctx && ctx->game ? 1 : 0;
}

uint64_t u1_main_base(u1_context* ctx) {
  return ctx && ctx->game ? ctx->game->mainBase() : 0;
}

uint64_t u1_hyperion_base(u1_context* ctx) {
  return ctx && ctx->game ? ctx->game->hyperionBase() : 0;
}

int u1_process_read(u1_context* ctx, uint64_t address, void* out, int size) {
  if (!ctx || !ctx->process) return fail(ctx, kNotAttached, "not attached");
  if (!out || size < 0) return fail(ctx, kInvalidArgument, "invalid read buffer");
  if (!ctx->process->readMemory(static_cast<uintptr_t>(address), out,
                                static_cast<size_t>(size))) {
    return fail(ctx, kMemoryReadFailed, "memory read failed");
  }
  clearError(ctx);
  return U1_OK;
}

int u1_process_write(u1_context* ctx, uint64_t address, const void* in, int size) {
  if (!ctx || !ctx->process) return fail(ctx, kNotAttached, "not attached");
  if (!in || size < 0) return fail(ctx, kInvalidArgument, "invalid write buffer");
  if (!ctx->process->writeMemory(static_cast<uintptr_t>(address), in,
                                 static_cast<size_t>(size))) {
    return fail(ctx, kMemoryWriteFailed, "memory write failed");
  }
  clearError(ctx);
  return U1_OK;
}

uint64_t u1_datamodel(u1_context* ctx) {
  if (!ctx || !ctx->game) return 0;
  auto dm = ctx->game->dataModel();
  return dm ? static_cast<uint64_t>(*dm) : 0;
}

uint64_t u1_script_context(u1_context* ctx) {
  if (!ctx || !ctx->game) return 0;
  auto context = ctx->game->scriptContext();
  return context ? static_cast<uint64_t>(*context) : 0;
}

int64_t u1_place_id(u1_context* ctx, int* ok) {
  if (ok) *ok = 0;
  if (!ctx || !ctx->game) return 0;
  auto value = ctx->game->placeId();
  if (!value) return 0;
  if (ok) *ok = 1;
  return static_cast<int64_t>(*value);
}

int u1_game_loaded(u1_context* ctx, int* ok) {
  if (ok) *ok = 0;
  if (!ctx || !ctx->game) return 0;
  auto value = ctx->game->gameLoaded();
  if (!value) return 0;
  if (ok) *ok = 1;
  return *value ? 1 : 0;
}

uint64_t u1_find_first_child(u1_context* ctx, uint64_t instance, const char* name,
                             int recursive) {
  if (!ctx || !ctx->game || instance == 0 || !name) return 0;
  Instance root(ctx->game.get(), static_cast<uintptr_t>(instance));
  auto found = root.findFirstChild(name, recursive != 0);
  return found ? static_cast<uint64_t>(found->address()) : 0;
}

uint64_t u1_find_first_child_of_class(u1_context* ctx, uint64_t instance, const char* class_name,
                                      int recursive) {
  if (!ctx || !ctx->game || instance == 0 || !class_name) return 0;
  Instance root(ctx->game.get(), static_cast<uintptr_t>(instance));
  auto found = root.findFirstChildOfClass(class_name, recursive != 0);
  return found ? static_cast<uint64_t>(found->address()) : 0;
}

int u1_instance_name(u1_context* ctx, uint64_t instance, char* out, int out_size) {
  if (!ctx || !ctx->game) return fail(ctx, kNotAttached, "not attached");
  if (instance == 0) return fail(ctx, kInvalidArgument, "instance address is null");
  Instance handle(ctx->game.get(), static_cast<uintptr_t>(instance));
  auto name = handle.name();
  if (!name) return fail(ctx, kMemoryReadFailed, "instance name is not readable");
  return copyOut(ctx, *name, out, out_size);
}

uint64_t u1_instance_parent(u1_context* ctx, uint64_t instance) {
  if (!ctx || !ctx->game || instance == 0) return 0;
  Instance handle(ctx->game.get(), static_cast<uintptr_t>(instance));
  auto parent = handle.parent();
  return parent ? static_cast<uint64_t>(parent->address()) : 0;
}

int u1_instance_children(u1_context* ctx, uint64_t instance, uint64_t* out, int capacity) {
  if (!ctx || !ctx->game) return -kNotAttached;
  if (instance == 0) return -kInvalidArgument;
  Instance handle(ctx->game.get(), static_cast<uintptr_t>(instance));
  const auto children = handle.children();
  if (out && capacity > 0) {
    const size_t count =
        children.size() < static_cast<size_t>(capacity) ? children.size() : static_cast<size_t>(capacity);
    for (size_t i = 0; i < count; ++i) out[i] = static_cast<uint64_t>(children[i].address());
  }
  return static_cast<int>(children.size());
}

int u1_task_job_count(u1_context* ctx) {
  if (!ctx || !ctx->game) return -kNotAttached;
  auto scheduler = ctx->game->scheduler();
  if (!scheduler) return 0;
  return static_cast<int>(scheduler->jobs().size());
}

int u1_task_job_name(u1_context* ctx, int index, char* out, int out_size) {
  if (!ctx || !ctx->game) return fail(ctx, kNotAttached, "not attached");
  auto scheduler = ctx->game->scheduler();
  if (!scheduler) return fail(ctx, kNotFound, "TaskScheduler is not available");
  const auto jobs = scheduler->jobs();
  if (index < 0 || static_cast<size_t>(index) >= jobs.size()) {
    return fail(ctx, kInvalidArgument, "job index out of range");
  }
  return copyOut(ctx, jobs[static_cast<size_t>(index)].name, out, out_size);
}

namespace {

int finishExecution(u1_context* ctx, const Result<executor::ExecutionResult>& result,
                    char* out_message, int out_size) {
  if (!result) {
    if (out_message && out_size > 0) {
      std::strncpy(out_message, result.error().message.c_str(), static_cast<size_t>(out_size - 1));
      out_message[out_size - 1] = '\0';
    }
    return fail(ctx, result.error());
  }
  const auto& execution = result.value();
  if (out_message && out_size > 0) {
    std::strncpy(out_message, execution.message.c_str(), static_cast<size_t>(out_size - 1));
    out_message[out_size - 1] = '\0';
  }
  if (!execution.success) {
    return fail(ctx, kExecutionError,
                execution.message.empty() ? "script execution failed" : execution.message);
  }
  clearError(ctx);
  return U1_OK;
}

executor::InProcessVmBackend* ensureBackend(u1_context* ctx) {
  if (!ctx->engine) {
    ctx->engine = std::make_unique<executor::ScriptEngine>(
        std::make_unique<executor::InProcessVmBackend>(ctx->game->luau()));
  }
  auto* backend = dynamic_cast<executor::InProcessVmBackend*>(&ctx->engine->backend());
  if (backend) {
    backend->setFilesystem(&ctx->environment.filesystem());
    if (ctx->opcodeMap && ctx->opcodeMap->valid()) backend->setOpcodeMap(*ctx->opcodeMap);
  }
  return backend;
}

}  // namespace

int u1_execute(u1_context* ctx, const char* source, const char* chunk_name, char* out_message,
               int out_size) {
  if (!ctx || !ctx->game) return fail(ctx, kNotAttached, "not attached");
  if (!source) return fail(ctx, kInvalidArgument, "source is null");
  ensureBackend(ctx);
  const std::string chunk = chunk_name && *chunk_name ? chunk_name : "=unitedone";
  return finishExecution(ctx, ctx->engine->execute(source, chunk), out_message, out_size);
}

int u1_probe(u1_context* ctx, char* out_message, int out_size) {
  if (!ctx || !ctx->game) return fail(ctx, kNotAttached, "not attached");
  ensureBackend(ctx);
  return finishExecution(ctx, ctx->engine->probe(), out_message, out_size);
}

int u1_execute_bytecode(u1_context* ctx, const void* bytecode, int size, const char* chunk_name,
                        char* out_message, int out_size) {
  if (!ctx || !ctx->game) return fail(ctx, kNotAttached, "not attached");
  if (!bytecode || size <= 0) return fail(ctx, kInvalidArgument, "bytecode is empty");
  if (!ctx->opcodeMap || !ctx->opcodeMap->valid()) {
    return fail(ctx, kUnsupported, "no opcode map loaded; call u1_opcode_map_load first");
  }
  if (executor::InProcessVmBackend* backend = ensureBackend(ctx)) {
    backend->setOpcodeMap(*ctx->opcodeMap);
  }
  const std::string chunk = chunk_name && *chunk_name ? chunk_name : "=unitedone";
  return finishExecution(
      ctx,
      ctx->engine->executeBytecode(
          std::string_view(static_cast<const char*>(bytecode), static_cast<size_t>(size)), chunk),
      out_message, out_size);
}

int u1_set_identity(u1_context* ctx, int identity) {
  if (!ctx) return -kInvalidArgument;
  ctx->environment.setIdentity(identity);
  if (ctx->engine) ctx->engine->backend().setIdentity(identity);
  return U1_OK;
}

int u1_get_identity(u1_context* ctx) {
  if (!ctx) return -kInvalidArgument;
  if (ctx->engine) return ctx->engine->backend().identity();
  return ctx->environment.identity();
}

int u1_set_workspace(u1_context* ctx, const char* directory) {
  if (!ctx || !directory) return -kInvalidArgument;
  auto status = ctx->environment.filesystem().setWorkspace(directory);
  if (!status) return fail(ctx, status.error());
  clearError(ctx);
  return U1_OK;
}

int u1_read_file(u1_context* ctx, const char* path, char* out, int out_size) {
  if (!ctx || !path) return -kInvalidArgument;
  auto result = ctx->environment.filesystem().readFile(path);
  if (!result) return fail(ctx, result.error());
  return copyOut(ctx, result.value(), out, out_size);
}

int u1_write_file(u1_context* ctx, const char* path, const char* data, int append) {
  if (!ctx || !path || !data) return -kInvalidArgument;
  auto status = ctx->environment.filesystem().writeFile(path, data, append != 0);
  if (!status) return fail(ctx, status.error());
  clearError(ctx);
  return U1_OK;
}

int u1_delete_file(u1_context* ctx, const char* path) {
  if (!ctx || !path) return -kInvalidArgument;
  auto status = ctx->environment.filesystem().deleteFile(path);
  if (!status) return fail(ctx, status.error());
  clearError(ctx);
  return U1_OK;
}

int u1_make_folder(u1_context* ctx, const char* path) {
  if (!ctx || !path) return -kInvalidArgument;
  auto status = ctx->environment.filesystem().makeFolder(path);
  if (!status) return fail(ctx, status.error());
  clearError(ctx);
  return U1_OK;
}

int u1_delete_folder(u1_context* ctx, const char* path) {
  if (!ctx || !path) return -kInvalidArgument;
  auto status = ctx->environment.filesystem().deleteFolder(path);
  if (!status) return fail(ctx, status.error());
  clearError(ctx);
  return U1_OK;
}

int u1_file_exists(u1_context* ctx, const char* path, int* is_folder) {
  if (is_folder) *is_folder = 0;
  if (!ctx || !path) return -kInvalidArgument;
  auto exists = ctx->environment.filesystem().exists(path);
  if (!exists) return fail(ctx, exists.error());
  if (!*exists) return 0;
  auto folder = ctx->environment.filesystem().isFolder(path);
  if (is_folder && folder && *folder) *is_folder = 1;
  return 1;
}

int u1_list_files(u1_context* ctx, const char* path, char* out, int out_size) {
  if (!ctx || !path) return -kInvalidArgument;
  auto entries = ctx->environment.filesystem().list(path);
  if (!entries) return fail(ctx, entries.error());
  Json array = Json::array();
  for (const std::string& entry : entries.value()) array.push(Json(entry));
  return copyOut(ctx, array.dump(0), out, out_size);
}

int u1_set_clipboard(u1_context* ctx, const char* text) {
  if (!ctx || !text) return -kInvalidArgument;
  auto status = ctx->environment.setClipboard(text);
  if (!status) return fail(ctx, status.error());
  clearError(ctx);
  return U1_OK;
}

int u1_get_clipboard(u1_context* ctx, char* out, int out_size) {
  if (!ctx) return -kInvalidArgument;
  return copyOut(ctx, ctx->environment.clipboard(), out, out_size);
}

int u1_http_request(u1_context* ctx, const char* method, const char* url,
                    const char* headers_json, const char* body, char* out, int out_size) {
  if (!ctx || !url) return -kInvalidArgument;
  executor::HttpRequest request;
  request.method = method && *method ? method : "GET";
  request.url = url;
  if (body) request.body = body;
  if (headers_json && *headers_json) {
    auto parsed = Json::parse(headers_json);
    if (!parsed) return fail(ctx, parsed.error());
    if (parsed.value().isObject()) {
      for (const auto& member : parsed.value().members()) {
        if (member.second.isString()) {
          request.headers.emplace_back(member.first, member.second.asString());
        }
      }
    }
  }
  auto response = ctx->environment.http(request);
  if (!response) return fail(ctx, response.error());
  Json document = Json::object();
  document.set("status", Json(static_cast<int64_t>(response.value().status)));
  document.set("body", Json(response.value().body));
  Json headers = Json::object();
  for (const auto& header : response.value().headers) {
    headers.set(header.first, Json(header.second));
  }
  document.set("headers", std::move(headers));
  return copyOut(ctx, document.dump(0), out, out_size);
}


int u1_run_self_test(u1_context* ctx, char* out_json, int out_size) {
  if (!ctx || !ctx->game) return fail(ctx, kNotAttached, "not attached");
  const SelfTestReport report = ctx->game->runSelfTest();
  ctx->lastError = report.ok ? "" : report.summary();
  return copyOut(ctx, report.toJson().dump(2), out_json, out_size);
}

int u1_wait_for_datamodel(u1_context* ctx, int timeout_ms) {
  if (!ctx || !ctx->game) return fail(ctx, kNotAttached, "not attached");
  if (ctx->game->waitForDataModel(timeout_ms)) {
    clearError(ctx);
    return U1_OK;
  }
  return fail(ctx, kTimeout, "timed out waiting for the DataModel pointer chain");
}

int u1_opcode_map_set_tables(u1_context* ctx, const uint8_t* lookup_wire_to_internal,
                             const uint8_t* decode_internal_to_standard) {
  if (!ctx || !lookup_wire_to_internal || !decode_internal_to_standard) return -kInvalidArgument;
  auto map = OpcodeMap::fromTables(lookup_wire_to_internal, decode_internal_to_standard);
  if (!map) {
    return fail(ctx, kInvalidArgument, "opcode tables are not a permutation of 0..255");
  }
  ctx->opcodeMap = *map;
  clearError(ctx);
  return U1_OK;
}

int u1_opcode_map_load(u1_context* ctx) {
  if (!ctx) return -kInvalidArgument;
  if (!ctx->game) return fail(ctx, kNotAttached, "not attached");
  auto lookupAddress = ctx->game->resolveMainRva("OpcodeLookupTable");
  if (!lookupAddress) {
    return fail(ctx, kOffsetMissing, "offset 'OpcodeLookupTable' is not in the offset set");
  }
  auto decodeAddress = ctx->game->resolveMainRva("OpcodeDecodeTable");
  if (!decodeAddress) {
    return fail(ctx, kOffsetMissing, "offset 'OpcodeDecodeTable' is not in the offset set");
  }
  uint8_t lookup[OpcodeMap::kOpcodeCount];
  uint8_t decode[OpcodeMap::kOpcodeCount];
  if (!ctx->game->process().readMemory(*lookupAddress, lookup, sizeof(lookup))) {
    return fail(ctx, kMemoryReadFailed, "cannot read OpcodeLookupTable");
  }
  if (!ctx->game->process().readMemory(*decodeAddress, decode, sizeof(decode))) {
    return fail(ctx, kMemoryReadFailed, "cannot read OpcodeDecodeTable");
  }
  auto map = OpcodeMap::fromTables(lookup, decode);
  if (!map) {
    return fail(ctx, kInvalidOffsets,
                "opcode tables are not a permutation of 0..255 (wrong offsets or build)");
  }
  ctx->opcodeMap = *map;
  if (ctx->engine) {
    if (auto* backend = dynamic_cast<executor::InProcessVmBackend*>(&ctx->engine->backend())) {
      backend->setOpcodeMap(*ctx->opcodeMap);
    }
  }
  clearError(ctx);
  return U1_OK;
}

int u1_opcode_map_loaded(u1_context* ctx) {
  return ctx && ctx->opcodeMap && ctx->opcodeMap->valid() ? 1 : 0;
}

int u1_opcode_map_is_identity(u1_context* ctx) {
  return ctx && ctx->opcodeMap && ctx->opcodeMap->valid() && ctx->opcodeMap->isIdentity() ? 1 : 0;
}

int u1_opcode_encode(u1_context* ctx, int standard_opcode) {
  if (!ctx || !ctx->opcodeMap || !ctx->opcodeMap->valid()) return -1;
  if (standard_opcode < 0 || standard_opcode > 255) return -1;
  return ctx->opcodeMap->encode(static_cast<uint8_t>(standard_opcode));
}

int u1_opcode_decode(u1_context* ctx, int wire_opcode) {
  if (!ctx || !ctx->opcodeMap || !ctx->opcodeMap->valid()) return -1;
  if (wire_opcode < 0 || wire_opcode > 255) return -1;
  return ctx->opcodeMap->decode(static_cast<uint8_t>(wire_opcode));
}

int u1_encode_bytecode(u1_context* ctx, const void* in, int in_size, void* out, int out_size) {
  if (!ctx || !in || in_size <= 0) return -kInvalidArgument;
  if (!ctx->opcodeMap || !ctx->opcodeMap->valid()) {
    return fail(ctx, kUnsupported, "no opcode map loaded; call u1_opcode_map_load first");
  }
  auto encoded = encodeBytecodeForBuild(std::string_view(static_cast<const char*>(in),
                                                        static_cast<size_t>(in_size)),
                                        *ctx->opcodeMap);
  if (!encoded) return fail(ctx, kInvalidArgument, "input is not parseable Luau bytecode");
  const int required = static_cast<int>(encoded->size());
  if (!out || out_size < required) return required;
  std::memcpy(out, encoded->data(), encoded->size());
  clearError(ctx);
  return U1_OK;
}

int u1_server_start(u1_context* ctx, int port, const char* token) {
  if (!ctx) return -kInvalidArgument;
  if (port < 0 || port > 65535) return fail(ctx, kInvalidArgument, "port out of range");
  u1_server_stop(ctx);
  ctx->server = std::make_unique<LocalHttpServer>();
  ctx->serverToken = token ? token : "";
  std::string error;
  if (!ctx->server->start(port, [ctx](const LocalHttpRequest& request) {
        return handleServerRequest(ctx, request);
      },
                              &error)) {
    ctx->server.reset();
    ctx->serverToken.clear();
    return fail(ctx, kIoError, error.empty() ? "failed to start local server" : error);
  }
  clearError(ctx);
  return U1_OK;
}

int u1_server_stop(u1_context* ctx) {
  if (!ctx) return -kInvalidArgument;
  if (ctx->server) {
    ctx->server->stop();
    ctx->server.reset();
  }
  ctx->serverToken.clear();
  return U1_OK;
}

int u1_server_port(u1_context* ctx) {
  return ctx && ctx->server && ctx->server->running() ? ctx->server->port() : 0;
}

int u1_set_log_file(u1_context* ctx, const char* path) {
  if (!ctx || !path) return -kInvalidArgument;
  ctx->logFilePath = path;
  return U1_OK;
}

}  // extern "C"
