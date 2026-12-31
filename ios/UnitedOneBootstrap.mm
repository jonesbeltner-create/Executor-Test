#import <Foundation/Foundation.h>
#import <dispatch/dispatch.h>

#include <string>

#include "unitedone/c_api.h"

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
