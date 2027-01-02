#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#include "unitedone/bytecode.hpp"
#include "unitedone/export.hpp"
#include "unitedone/executor/environment.hpp"
#include "unitedone/executor/filesystem.hpp"
#include "unitedone/luau.hpp"

namespace unitedone::executor {

// Installs UnitedOne's C closures into a Lua state's globals table through the
// resolved Luau C API. The closures are thin wrappers over the API so scripts
// can call back into the executor (the UNC/sUNC environment library).
//
// Scripts run with a dedicated executor environment table (getgenv) whose
// __index metatable falls through to the game's globals (getrenv).
class LuauEnvironment {
 public:
  explicit LuauEnvironment(LuauVm::Api api);
  ~LuauEnvironment();

  LuauEnvironment(const LuauEnvironment&) = delete;
  LuauEnvironment& operator=(const LuauEnvironment&) = delete;

  // Registers the globals on `globalState` (a lua_State*). Idempotent: a second
  // call with the same state returns true without touching the VM. Optional
  // groups (loadstring, introspection, raw metatables, filesystem) are only
  // registered when the build provides the entry points they need.
  bool install(void* globalState, std::string* reason = nullptr);
  // Delivers queued platform events (WebSocket callbacks) into `thread`; must
  // run on the VM thread. Called before each script execution.
  void pumpEvents(void* thread);
  bool installed() const { return installedState_ != nullptr; }
  void* installedState() const { return installedState_; }

  // True once the executor environment table (getgenv) exists in the globals.
  bool hasGlobalEnv() const { return globalEnvReady_; }
  // Sets the executor environment table as the fenv of the function on top of
  // `thread`'s stack (the chunk lua_load just produced). Returns false when
  // the table or lua_setfenv is unavailable, leaving the chunk unchanged.
  bool applyGlobalEnvironment(void* thread);

  // Sandboxed filesystem backing readfile/writefile/listfiles/... (not owned;
  // the closures read the current workspace on every call).
  void setFilesystem(SandboxFilesystem* filesystem) { filesystem_ = filesystem; }
  SandboxFilesystem* filesystem() const { return filesystem_; }

  // Platform integrations for setclipboard/getclipboard/isrbxactive/request.
  // Empty handlers mean the capability is unavailable and the closure raises.
  struct Platform {
    std::function<std::string()> readClipboard;
    std::function<bool(std::string_view)> writeClipboard;
    std::function<bool()> isActive;
    // Performs an HTTP request; returns false and fills *error on transport
    // failure (non-2xx statuses are still successful requests).
    std::function<bool(const HttpRequest&, HttpResponse&, std::string&)> httpRequest;
    // Executor console backing rconsoleprint/info/warn/err (kind: 0 print,
    // 1 info, 2 warn, 3 error), rconsoleclear, rconsolename and
    // rconsoleinput. Empty handlers make output a no-op and input return "".
    std::function<void(std::string_view, int)> consoleWrite;
    std::function<void()> consoleClear;
    std::function<void(std::string_view)> consoleName;
    std::function<std::string()> consoleInput;
    // Shows a message box (messagebox(text, title)). Empty handler raises.
    std::function<void(std::string_view, std::string_view)> messageBox;
    // Publishes a workspace file as a Roblox content asset (getcustomasset);
    // fills *url with the rbxasset:// content URL. Empty handler raises.
    std::function<bool(std::string_view, std::string_view, std::string&, std::string&)>
        customAsset;
    // Native renderer behind Drawing.new: create(id, type), update a property
    // (value encoded as text: "1"/"0", decimal, "r,g,b", "x,y", raw string) and
    // destroy. Empty handlers make Drawing.new raise.
    std::function<void(int, std::string_view)> drawCreate;
    std::function<void(int, std::string_view, std::string_view)> drawUpdate;
    std::function<void(int)> drawDestroy;
    // WebSocket.connect: open a socket (positive id, or 0 with *error filled),
    // send text, close, and drain queued events (kind 0 = message with the text
    // payload, 1 = closed).
    std::function<int(std::string_view, std::string&)> webSocketOpen;
    std::function<bool(int, std::string_view)> webSocketSend;
    std::function<void(int)> webSocketClose;
    std::function<bool(int&, int&, std::string&)> webSocketPoll;
  };
  void setPlatform(Platform platform) { platform_ = std::move(platform); }
  const Platform& platform() const { return platform_; }

  // Game integrations for getfflag/setfflag/setfpscap. Empty handlers mean
  // the capability is unavailable: getfflag returns nil, setfflag returns
  // false and setfpscap raises.
  struct GameHooks {
    std::function<std::optional<std::string>(std::string_view)> getFFlag;
    std::function<bool(std::string_view, std::string_view)> setFFlag;
    std::function<std::optional<double>()> getFrameDelay;
    std::function<bool(double)> setFrameDelay;
  };
  void setGameHooks(GameHooks hooks) { gameHooks_ = std::move(hooks); }
  const GameHooks& gameHooks() const { return gameHooks_; }

  // Threads created by the executor (checkcaller) and closures loaded by it
  // (isexecutorclosure).
  void registerThread(void* thread) { executorThreads_.insert(thread); }
  bool isExecutorThread(void* thread) const {
    return thread && executorThreads_.count(thread) != 0;
  }
  // Records a closure created by the executor together with its identity
  // (the prototype for Lua closures, the C function pointer for C closures).
  // isExecutorClosure re-reads the header so a freed closure whose address is
  // later reused by an unrelated closure is not reported as an executor one.
  void registerClosure(const void* closure);
  bool isExecutorClosure(const void* closure) const;

  // Opcode map used by loadstring() to encode freshly compiled chunks for the
  // build. When unset, compiled bytecode is loaded with standard opcodes.
  void setOpcodeMap(std::optional<OpcodeMap> map) { opcodeMap_ = std::move(map); }
  const std::optional<OpcodeMap>& opcodeMap() const { return opcodeMap_; }

  // Object layout used by the debug proto helpers (debug.getconstants/...).
  // Defaults match the 2.751.1608 build; the runtime overrides them from the
  // "Luau.<Name>" offset entries.
  void setLayout(const LuauVm::Layout& layout) { layout_ = layout; }
  const LuauVm::Layout& layout() const { return layout_; }

  // Thread identity (getthreadidentity/setthreadidentity). The identity lives
  // in the Roblox thread data object (L + Luau.StateThreadData): int identity
  // at Luau.ThreadDataIdentity and the capability mask at
  // Luau.ThreadDataCapabilities. initializeThreadIdentity gives a freshly
  // created executor thread its starting identity and the unsandboxed script
  // capabilities Roblox grants that identity.
  bool initializeThreadIdentity(void* thread, int identity) const;
  // Applies the thread's identity/capabilities to the calling OS thread's
  // security context (the same context Roblox's script scheduler pushes
  // around lua_resume) so Roblox's capability checks observe them.
  // `snapshot` must hold 0x38 bytes (16-byte aligned); restore it with
  // leaveThreadContext.
  bool enterThreadContext(void* thread, void* snapshot) const;
  void leaveThreadContext(void* snapshot) const;
  // Hands the chunk on top of `thread`'s stack to the game's scheduler through
  // the environment's task.spawn: Roblox creates a scheduler-owned thread for
  // it, so task.wait yields back to the game (the frame keeps rendering) and
  // the scheduler resumes the script afterwards, instead of the chunk running
  // synchronously inside the VM post-resume hook. The runner stored under
  // "__unitedone_runner" runs the chunk under pcall and reports errors to the
  // executor console. Returns false when the task library or the runner is
  // missing, so the caller can fall back to resuming the thread itself.
  bool spawnChunk(void* thread);
  // The runner ("__unitedone_runner" in the executor environment) calls
  // __unitedone_runner_begin() so the backend learns whether a spawned thread
  // actually started the chunk; the first runner to claim an armed execution
  // runs it and later ones (a queued thread that starts after the watchdog ran
  // the chunk inline) return without running it twice.
  void armRunner() {
    runnerStarted_.store(false, std::memory_order_release);
    deferredThread_ = nullptr;
  }
  void consumeRunner() { runnerStarted_.store(true, std::memory_order_release); }
  bool claimRunner() {
    bool expected = false;
    return runnerStarted_.compare_exchange_strong(expected, true, std::memory_order_acq_rel);
  }
  bool runnerStarted() const { return runnerStarted_.load(std::memory_order_acquire); }
  // Watchdog for the task.defer path: spawnChunk records the thread whose
  // chunk was queued; the VM thread's post-resume hook calls tickDeferredRunner
  // so a queued thread that never starts still runs the chunk (inline) instead
  // of silently doing nothing.
  void noteDeferredRunner(void* thread);
  void tickDeferredRunner();
  // How the last spawnChunk call handed the chunk off: "spawn"/"defer" when a
  // spawned thread started it, "defer-inline" when task.spawn did not start
  // the script and the caller has to run it inline, "inline" when the task
  // library or the runner is unavailable.
  const char* runnerPath() const { return runnerPath_; }
  // Pops the value on top of `thread`'s stack into the executor environment
  // table under `key` (used to store the error-reporting runner).
  bool storeEnvValue(void* thread, const char* key);
  // Roblox's capability check for a Lua frame ANDs the thread capabilities
  // with the mask referenced by the frame's prototype userdata
  // (Proto + Luau.ProtoUserdata). luau_load leaves it null, which selects the
  // engine default object (zero capabilities); grantProtoCapabilities points
  // the prototype tree loaded from `closure` at the executor thread's
  // capability mask so the frame keeps every capability the identity grants
  // and Roblox's per-call sandbox checks (getfenv/setfenv on an executor
  // closure) accept it.
  void grantProtoCapabilities(void* closure) const;
  uint64_t protoCapabilityMask() const;

  // Asynchronous HTTP for executor scripts: request() and game:HttpGet run the
  // transfer on a worker thread and the calling thread yields through the
  // game's scheduler (task.wait) until the response lands, so a slow URL never
  // blocks the game's script thread (which also serves touch input and every
  // other script). The C continuation re-checks the pending record on every
  // scheduler resume.
  struct PendingHttp {
    std::mutex mutex;
    void* thread = nullptr;
    int kind = 0;  // 0 = request() result table, 1 = game:HttpGet body string
    int anchor = 0;
    bool done = false;
    bool ok = false;
    int status = 0;
    std::string body;
    std::string error;
    std::vector<std::pair<std::string, std::string>> headers;
  };
  bool startHttpRequest(LuauVm::State* L, const HttpRequest& request, int kind);
  void tickHttp();
  std::shared_ptr<PendingHttp> takeCompletedHttp(void* thread);
  void finishHttp(void* thread);

  // Globals registered by install(), in registration order.
  static const char* const* globalNames();

 private:
  LuauVm::Api api_;
  std::optional<OpcodeMap> opcodeMap_;
  LuauVm::Layout layout_;
  void* installedState_ = nullptr;
  void applyProtoCapabilities(void* proto) const;
  SandboxFilesystem* filesystem_ = nullptr;
  Platform platform_;
  GameHooks gameHooks_;
  bool globalEnvReady_ = false;
  std::atomic<bool> runnerStarted_{false};
  const char* runnerPath_ = "inline";
  void* deferredThread_ = nullptr;
  std::chrono::steady_clock::time_point deferredSince_{};
  std::unordered_set<void*> executorThreads_;
  std::unordered_map<const void*, uint64_t> executorClosures_;
  mutable std::unordered_set<const void*> executorProtos_;
  mutable uint64_t protoCapabilities_ = 0;
  bool canYieldHttp(LuauVm::State* L) const;
  std::mutex httpMutex_;
  std::vector<std::shared_ptr<PendingHttp>> pendingHttp_;
  std::unordered_map<void*, std::shared_ptr<PendingHttp>> completedHttp_;
  int httpAnchorCounter_ = 0;
  bool httpTicking_ = false;
};

}  // namespace unitedone::executor
