#import <Foundation/Foundation.h>
#import <dispatch/dispatch.h>

#include <cstring>
#include <string>

#include "unitedone/c_api.h"

extern "C" void u1_ios_ui_start(void);

// UnitedOne iOS dylib bootstrap.
//
// Loaded into Roblox through LC_LOAD_DYLIB injection. The constructor does
// almost nothing: it schedules startup a few seconds later on a background
// queue so Roblox finishes launching and the game VM is up before the test
// console binds 127.0.0.1. Nothing calls into Roblox automatically; the tester
// loads the matching iOS offset set and attaches from the console page.

namespace {

constexpr int kDefaultPort = 38470;
constexpr const char* kDefaultToken = "unitedone";

u1_context* gContext = nullptr;

NSString* documentsDirectory() {
  NSArray<NSString*>* paths =
      NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
  return paths.firstObject ?: NSTemporaryDirectory();
}

void bootstrapLog(NSString* message) {
  NSString* line = [NSString stringWithFormat:@"[%@] %@\n", [NSDate date], message];
  NSString* logPath = [documentsDirectory() stringByAppendingPathComponent:@"unitedone.log"];
  NSFileManager* manager = [NSFileManager defaultManager];
  if (![manager fileExistsAtPath:logPath]) {
    [line writeToFile:logPath atomically:YES encoding:NSUTF8StringEncoding error:nil];
    return;
  }
  NSFileHandle* handle = [NSFileHandle fileHandleForWritingAtPath:logPath];
  if (!handle) return;
  @try {
    [handle seekToEndOfFile];
    [handle writeData:[line dataUsingEncoding:NSUTF8StringEncoding]];
  } @catch (__unused NSException* exception) {
  }
  [handle closeFile];
}

int configuredPort(NSString* configPath) {
  NSData* data = [NSData dataWithContentsOfFile:configPath];
  if (!data) return kDefaultPort;
  id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
  if (![parsed isKindOfClass:[NSDictionary class]]) return kDefaultPort;
  NSNumber* port = parsed[@"port"];
  if (![port isKindOfClass:[NSNumber class]]) return kDefaultPort;
  int value = port.intValue;
  return (value > 0 && value <= 65535) ? value : kDefaultPort;
}

std::string configuredToken(NSString* configPath) {
  NSData* data = [NSData dataWithContentsOfFile:configPath];
  if (!data) return kDefaultToken;
  id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
  if (![parsed isKindOfClass:[NSDictionary class]]) return kDefaultToken;
  NSString* token = parsed[@"token"];
  if (![token isKindOfClass:[NSString class]] || token.length == 0) return kDefaultToken;
  return std::string(token.UTF8String);
}

// queue_on_teleport: the Lua side appends scripts to
// Documents/UnitedOne/workspace/queue_on_teleport.lua. The dylib stays loaded
// across a teleport inside the same app process, so a timer watches the
// DataModel place id and runs (then deletes) the queued script when the place
// changes.
void startTeleportQueueWatcher(void) {
  static dispatch_source_t timer = nullptr;
  if (timer != nullptr) return;
  timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0,
                                 dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
  if (timer == nullptr) return;
  dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC),
                            2 * NSEC_PER_SEC, NSEC_PER_SEC / 2);
  dispatch_source_set_event_handler(timer, ^{
    int ok = 0;
    const int64_t place = u1_place_id(gContext, &ok);
    static int64_t lastPlace = 0;
    if (ok == 0 || place <= 0) return;
    if (lastPlace == 0) {
      lastPlace = place;
      return;
    }
    if (place == lastPlace) return;
    lastPlace = place;
    NSString* queuePath = @"queue_on_teleport.lua";
    const int needed = u1_read_file(gContext, queuePath.UTF8String, nullptr, 0);
    if (needed <= 0) return;
    std::string source(static_cast<size_t>(needed), '\0');
    if (u1_read_file(gContext, queuePath.UTF8String, source.data(), needed) != 0) return;
    source.resize(std::strlen(source.c_str()));
    if (source.empty()) return;
    char message[512] = {};
    const int exec = u1_execute(gContext, source.c_str(), "queue_on_teleport", message,
                                static_cast<int>(sizeof(message)));
    if (exec == 0) {
      bootstrapLog([NSString stringWithFormat:@"ran queued teleport script (place %lld)",
                                              (long long)place]);
    } else {
      bootstrapLog([NSString stringWithFormat:@"queued teleport script failed: %s",
                                              message[0] ? message : u1_last_error(gContext)]);
    }
    u1_delete_file(gContext, queuePath.UTF8String);
  });
  dispatch_resume(timer);
}

}  // namespace

extern "C" void u1_ios_bootstrap_start(int port, const char* token) {
  if (gContext != nullptr) return;
  @autoreleasepool {
    gContext = u1_create();
    NSString* documents = documentsDirectory();
    NSString* logPath = [documents stringByAppendingPathComponent:@"unitedone.log"];
    u1_set_log_file(gContext, logPath.UTF8String);
    // readfile/writefile/listfiles/... are sandboxed to Documents/UnitedOne/workspace.
    NSString* workspacePath = [[documents stringByAppendingPathComponent:@"UnitedOne"]
        stringByAppendingPathComponent:@"workspace"];
    if (u1_set_workspace(gContext, workspacePath.UTF8String) != 0) {
      bootstrapLog([NSString stringWithFormat:@"workspace setup failed: %s",
                                                 u1_last_error(gContext)]);
    }
    NSString* configPath = [documents stringByAppendingPathComponent:@"unitedone_config.json"];

    if (port <= 0) port = configuredPort(configPath);
    std::string tokenValue = (token && *token) ? std::string(token) : configuredToken(configPath);

    NSString* offsetsPath = [documents stringByAppendingPathComponent:@"unitedone_offsets.json"];
    // First launch of a bundled build: seed Documents/unitedone_offsets.json from
    // the copy shipped inside the app bundle so the executor works out of the box.
    if (![[NSFileManager defaultManager] fileExistsAtPath:offsetsPath]) {
      NSString* bundled = [[NSBundle mainBundle] pathForResource:@"unitedone_offsets" ofType:@"json"];
      if (bundled.length > 0) {
        NSError* copyError = nil;
        if ([[NSFileManager defaultManager] copyItemAtPath:bundled toPath:offsetsPath error:&copyError]) {
          bootstrapLog(@"seeded Documents/unitedone_offsets.json from the app bundle");
        } else {
          bootstrapLog([NSString stringWithFormat:@"could not seed offsets: %@", copyError]);
        }
      }
    }
    if ([[NSFileManager defaultManager] fileExistsAtPath:offsetsPath]) {
      NSString* json = [NSString stringWithContentsOfFile:offsetsPath
                                                encoding:NSUTF8StringEncoding
                                                   error:nil];
      if (json.length > 0) {
        const int rc = u1_load_offsets_json(gContext, json.UTF8String);
        bootstrapLog(rc == 0
                         ? @"loaded offset set from Documents/unitedone_offsets.json"
                         : [NSString stringWithFormat:@"offset set file rejected: %s",
                                                      u1_last_error(gContext)]);
      }
    }

    const int rc = u1_server_start(gContext, port, tokenValue.c_str());
    if (rc == 0) {
      bootstrapLog([NSString stringWithFormat:
                                 @"test console listening on http://127.0.0.1:%d (token: %s)",
                                 u1_server_port(gContext), tokenValue.c_str()]);
      startTeleportQueueWatcher();
      u1_ios_ui_start();
    } else {
      bootstrapLog([NSString stringWithFormat:@"failed to start test console: %s",
                                                 u1_last_error(gContext)]);
    }
  }
}

extern "C" u1_context* u1_ios_bootstrap_context(void) {
  return gContext;
}

__attribute__((constructor)) static void UnitedOneDylibInit(void) {
  // Delay startup so Roblox finishes its own launch before we touch anything.
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(3 * NSEC_PER_SEC)),
                 dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                   u1_ios_bootstrap_start(kDefaultPort, kDefaultToken);
                 });
}
