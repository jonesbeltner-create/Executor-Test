#import "UnitedOne.h"

#import <UIKit/UIKit.h>

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "unitedone/c_api.h"

NSErrorDomain const U1ErrorDomain = @"com.unitedone.error";

namespace {

NSString *lastErrorString(u1_context *ctx, NSString *fallback) {
  const char *message = u1_last_error(ctx);
  if (message && *message) return [NSString stringWithUTF8String:message];
  return fallback;
}

NSError *makeError(u1_context *ctx, int rc, NSString *fallback) {
  NSString *description = lastErrorString(ctx, fallback);
  return [NSError errorWithDomain:U1ErrorDomain
                             code:(rc < 0 ? -rc : rc)
                         userInfo:@{NSLocalizedDescriptionKey : description}];
}

}  // namespace

@implementation U1Context {
  u1_context *_ctx;
}

+ (instancetype)context {
  return [[self alloc] init];
}

- (instancetype)init {
  self = [super init];
  if (self) _ctx = u1_create();
  return self;
}

- (void)dealloc {
  if (_ctx) u1_destroy(_ctx);
}

- (BOOL)loadOffsetsJSON:(NSString *)json error:(NSError **)error {
  const int rc = u1_load_offsets_json(_ctx, json.UTF8String);
  if (rc == 0) return YES;
  if (error) *error = makeError(_ctx, rc, @"failed to load offset set");
  return NO;
}

- (nullable NSString *)offsetsJSON {
  const char *json = u1_offsets_json(_ctx);
  return json ? [NSString stringWithUTF8String:json] : nil;
}

- (BOOL)attachInProcessWithError:(NSError **)error {
  const int rc = u1_attach_self(_ctx);
  if (rc == 0) return YES;
  if (error) *error = makeError(_ctx, rc, @"attach failed");
  return NO;
}

- (BOOL)attachToPID:(int)pid error:(NSError **)error {
  const int rc = u1_attach_pid(_ctx, pid);
  if (rc == 0) return YES;
  if (error) *error = makeError(_ctx, rc, @"attach failed");
  return NO;
}

- (BOOL)isAttached {
  return u1_is_attached(_ctx) != 0;
}

- (uint64_t)mainBase {
  return u1_main_base(_ctx);
}

- (uint64_t)dataModelAddress {
  return u1_datamodel(_ctx);
}

- (uint64_t)scriptContextAddress {
  return u1_script_context(_ctx);
}

- (int64_t)placeId {
  return u1_place_id(_ctx, nullptr);
}

- (BOOL)gameLoaded {
  return u1_game_loaded(_ctx, nullptr) != 0;
}

- (nullable NSString *)instanceName:(uint64_t)instance {
  char buffer[512] = {0};
  const int rc = u1_instance_name(_ctx, instance, buffer, static_cast<int>(sizeof(buffer)));
  if (rc == 0) return [NSString stringWithUTF8String:buffer];
  if (rc > 0) {
    std::vector<char> dynamic(static_cast<size_t>(rc), '\0');
    if (u1_instance_name(_ctx, instance, dynamic.data(), rc) == 0) {
      return [NSString stringWithUTF8String:dynamic.data()];
    }
  }
  return nil;
}

- (uint64_t)instanceParent:(uint64_t)instance {
  return u1_instance_parent(_ctx, instance);
}

- (NSArray<NSNumber *> *)childrenOf:(uint64_t)instance {
  const int count = u1_instance_children(_ctx, instance, nullptr, 0);
  if (count <= 0) return @[];
  std::vector<uint64_t> children(static_cast<size_t>(count));
  const int written = u1_instance_children(_ctx, instance, children.data(), count);
  NSMutableArray<NSNumber *> *result = [NSMutableArray array];
  for (int i = 0; i < written && i < count; ++i) {
    [result addObject:@(children[static_cast<size_t>(i)])];
  }
  return result;
}

- (uint64_t)findFirstChild:(uint64_t)instance
                      name:(NSString *)name
                 recursive:(BOOL)recursive {
  return u1_find_first_child(_ctx, instance, name.UTF8String, recursive ? 1 : 0);
}

- (NSInteger)taskJobCount {
  const int count = u1_task_job_count(_ctx);
  return count > 0 ? count : 0;
}

- (nullable NSString *)taskJobNameAtIndex:(NSInteger)index {
  char buffer[256] = {0};
  const int rc = u1_task_job_name(_ctx, static_cast<int>(index), buffer,
                                  static_cast<int>(sizeof(buffer)));
  if (rc == 0) return [NSString stringWithUTF8String:buffer];
  return nil;
}

- (nullable NSString *)execute:(NSString *)source
                     chunkName:(nullable NSString *)chunkName
                         error:(NSError **)error {
  char message[1024] = {0};
  const char *chunk = chunkName.length > 0 ? chunkName.UTF8String : "=unitedone";
  const int rc = u1_execute(_ctx, source.UTF8String, chunk, message,
                            static_cast<int>(sizeof(message)));
  if (rc == 0) return nil;
  if (error) {
    NSString *description = message[0] ? [NSString stringWithUTF8String:message]
                                       : lastErrorString(_ctx, @"execution failed");
    *error = [NSError errorWithDomain:U1ErrorDomain
                                 code:(rc < 0 ? -rc : rc)
                             userInfo:@{NSLocalizedDescriptionKey : description}];
  }
  return message[0] ? [NSString stringWithUTF8String:message] : lastErrorString(_ctx, @"execution failed");
}

- (BOOL)setIdentity:(int)identity {
  return u1_set_identity(_ctx, identity) == 0;
}

- (int)identity {
  return u1_get_identity(_ctx);
}

- (BOOL)setWorkspace:(NSString *)directory error:(NSError **)error {
  const int rc = u1_set_workspace(_ctx, directory.UTF8String);
  if (rc == 0) return YES;
  if (error) *error = makeError(_ctx, rc, @"failed to set workspace");
  return NO;
}

- (nullable NSString *)readFile:(NSString *)path error:(NSError **)error {
  char buffer[4096] = {0};
  int rc = u1_read_file(_ctx, path.UTF8String, buffer, static_cast<int>(sizeof(buffer)));
  if (rc > 0) {
    std::vector<char> dynamic(static_cast<size_t>(rc), '\0');
    rc = u1_read_file(_ctx, path.UTF8String, dynamic.data(), rc);
    if (rc == 0) return [NSString stringWithUTF8String:dynamic.data()];
  }
  if (rc == 0) return [NSString stringWithUTF8String:buffer];
  if (error) *error = makeError(_ctx, rc, @"failed to read file");
  return nil;
}

- (BOOL)writeFile:(NSString *)path
             data:(NSString *)data
           append:(BOOL)append
            error:(NSError **)error {
  const int rc = u1_write_file(_ctx, path.UTF8String, data.UTF8String, append ? 1 : 0);
  if (rc == 0) return YES;
  if (error) *error = makeError(_ctx, rc, @"failed to write file");
  return NO;
}

- (BOOL)deleteFile:(NSString *)path error:(NSError **)error {
  const int rc = u1_delete_file(_ctx, path.UTF8String);
  if (rc == 0) return YES;
  if (error) *error = makeError(_ctx, rc, @"failed to delete file");
  return NO;
}

- (BOOL)makeFolder:(NSString *)path error:(NSError **)error {
  const int rc = u1_make_folder(_ctx, path.UTF8String);
  if (rc == 0) return YES;
  if (error) *error = makeError(_ctx, rc, @"failed to create folder");
  return NO;
}

- (BOOL)deleteFolder:(NSString *)path error:(NSError **)error {
  const int rc = u1_delete_folder(_ctx, path.UTF8String);
  if (rc == 0) return YES;
  if (error) *error = makeError(_ctx, rc, @"failed to delete folder");
  return NO;
}

- (BOOL)fileExists:(NSString *)path isFolder:(nullable BOOL *)isFolder {
  int folder = 0;
  const int rc = u1_file_exists(_ctx, path.UTF8String, &folder);
  if (isFolder) *isFolder = folder != 0;
  return rc == 1;
}

- (nullable NSArray<NSString *> *)listFiles:(NSString *)path error:(NSError **)error {
  char buffer[4096] = {0};
  int rc = u1_list_files(_ctx, path.UTF8String, buffer, static_cast<int>(sizeof(buffer)));
  if (rc > 0) {
    std::vector<char> dynamic(static_cast<size_t>(rc), '\0');
    rc = u1_list_files(_ctx, path.UTF8String, dynamic.data(), rc);
    if (rc == 0) {
      NSData *data = [NSData dataWithBytes:dynamic.data() length:strlen(dynamic.data())];
      id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
      return [parsed isKindOfClass:[NSArray class]] ? parsed : @[];
    }
  }
  if (rc == 0) {
    NSData *data = [NSData dataWithBytes:buffer length:strlen(buffer)];
    id parsed = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
    return [parsed isKindOfClass:[NSArray class]] ? parsed : @[];
  }
  if (error) *error = makeError(_ctx, rc, @"failed to list files");
  return nil;
}

- (BOOL)setClipboard:(NSString *)text error:(NSError **)error {
  const int rc = u1_set_clipboard(_ctx, text.UTF8String);
  if (rc == 0) return YES;
  if (error) *error = makeError(_ctx, rc, @"failed to set clipboard");
  return NO;
}

- (nullable NSString *)clipboard {
  char buffer[4096] = {0};
  const int rc = u1_get_clipboard(_ctx, buffer, static_cast<int>(sizeof(buffer)));
  return rc == 0 ? [NSString stringWithUTF8String:buffer] : nil;
}

@end

// Platform hooks for the Luau environment's clipboard/isrbxactive bindings.
// UIKit is main-thread only, so work is dispatched synchronously to the main
// queue when called from the VM thread.
namespace {

void u1RunOnMain(dispatch_block_t work) {
  if ([NSThread isMainThread]) {
    work();
  } else {
    dispatch_sync(dispatch_get_main_queue(), work);
  }
}

NSString *consoleLogPath() {
  NSArray<NSString *> *paths =
      NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
  NSString *documents = paths.firstObject ?: NSTemporaryDirectory();
  NSString *directory = [documents stringByAppendingPathComponent:@"UnitedOne"];
  [[NSFileManager defaultManager] createDirectoryAtPath:directory
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:nil];
  return [directory stringByAppendingPathComponent:@"console.log"];
}

void appendConsoleLog(NSString *text) {
  NSString *path = consoleLogPath();
  NSData *data = [text dataUsingEncoding:NSUTF8StringEncoding];
  if (!data) return;
  NSFileManager *manager = [NSFileManager defaultManager];
  if (![manager fileExistsAtPath:path]) {
    [data writeToFile:path atomically:YES];
    return;
  }
  NSFileHandle *handle = [NSFileHandle fileHandleForWritingAtPath:path];
  if (!handle) return;
  @try {
    [handle seekToEndOfFile];
    [handle writeData:data];
  } @catch (__unused NSException *exception) {
  }
  [handle closeFile];
}

}  // namespace

extern "C" int u1_ios_clipboard_set(const char *text) {
  if (!text) return 0;
  NSString *value = [NSString stringWithUTF8String:text];
  if (!value) return 0;
  __block BOOL ok = NO;
  u1RunOnMain(^{
    [UIPasteboard generalPasteboard].string = value;
    ok = [UIPasteboard generalPasteboard].string != nil;
  });
  return ok ? 1 : 0;
}

extern "C" char *u1_ios_clipboard_get(void) {
  __block NSString *value = nil;
  u1RunOnMain(^{
    value = [UIPasteboard generalPasteboard].string;
  });
  if (!value) return nullptr;
  const char *utf8 = value.UTF8String;
  return utf8 ? strdup(utf8) : nullptr;
}

extern "C" void u1_ios_clipboard_free(char *text) {
  free(text);
}

extern "C" int u1_ios_is_active(void) {
  __block BOOL active = NO;
  u1RunOnMain(^{
    active = [UIApplication sharedApplication].applicationState == UIApplicationStateActive;
  });
  return active ? 1 : 0;
}

extern "C" void u1_ios_console_write(int kind, const char *text) {
  @autoreleasepool {
    NSString *body = text ? [NSString stringWithUTF8String:text] : @"";
    if (!body) body = @"";
    NSString *prefix = @"";
    switch (kind) {
      case 1:
        prefix = @"[info] ";
        break;
      case 2:
        prefix = @"[warn] ";
        break;
      case 3:
        prefix = @"[error] ";
        break;
      default:
        break;
    }
    appendConsoleLog([NSString stringWithFormat:@"%@%@\n", prefix, body]);
    NSLog(@"[UnitedOne] %@%@", prefix, body);
  }
}

extern "C" void u1_ios_console_clear(void) {
  @autoreleasepool {
    NSString *path = consoleLogPath();
    [[NSFileManager defaultManager] createFileAtPath:path contents:[NSData data] attributes:nil];
  }
}

extern "C" void u1_ios_console_name(const char *name) {
  @autoreleasepool {
    NSString *title = name ? [NSString stringWithUTF8String:name] : @"";
    if (!title) title = @"";
    NSString *path = consoleLogPath();
    NSString *titlePath = [[path stringByDeletingLastPathComponent]
        stringByAppendingPathComponent:@"console_title.txt"];
    [title writeToFile:titlePath atomically:YES encoding:NSUTF8StringEncoding error:nil];
    appendConsoleLog([NSString stringWithFormat:@"=== %@ ===\n", title]);
  }
}

extern "C" void u1_ios_messagebox(const char *text, const char *title) {
  @autoreleasepool {
    NSString *message = text ? [NSString stringWithUTF8String:text] : @"";
    NSString *alertTitle = title ? [NSString stringWithUTF8String:title] : @"UnitedOne";
    if (!message) message = @"";
    if (alertTitle.length == 0) alertTitle = @"UnitedOne";
    dispatch_async(dispatch_get_main_queue(), ^{
      UIViewController *presenter = nil;
      for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
        if (![scene isKindOfClass:[UIWindowScene class]]) continue;
        UIWindowScene *windowScene = (UIWindowScene *)scene;
        for (UIWindow *window in windowScene.windows) {
          if (window.isKeyWindow && window.rootViewController) {
            presenter = window.rootViewController;
            break;
          }
        }
        if (!presenter) {
          for (UIWindow *window in windowScene.windows) {
            if (window.rootViewController) {
              presenter = window.rootViewController;
              break;
            }
          }
        }
        if (presenter) break;
      }
      while (presenter.presentedViewController) presenter = presenter.presentedViewController;
      if (!presenter) return;
      UIAlertController *alert =
          [UIAlertController alertControllerWithTitle:alertTitle
                                              message:message
                                       preferredStyle:UIAlertControllerStyleAlert];
      [alert addAction:[UIAlertAction actionWithTitle:@"OK"
                                                style:UIAlertActionStyleDefault
                                              handler:nil]];
      [presenter presentViewController:alert animated:YES completion:nil];
    });
  }
}

extern "C" int u1_ios_http_request(const char *method, const char *url, const char *headers,
                                   const char *body, size_t bodyLength, int timeoutMs,
                                   int *outStatus, char **outHeaders, char **outBody,
                                   size_t *outBodyLength, char **outError) {
  @autoreleasepool {
    if (!method || !url) {
      if (outError) *outError = strdup("invalid request");
      return -1;
    }
    NSString *urlString = [NSString stringWithUTF8String:url];
    NSURL *nsurl = urlString.length ? [NSURL URLWithString:urlString] : nil;
    if (!nsurl) {
      if (outError) *outError = strdup("invalid URL");
      return -1;
    }
    NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:nsurl];
    request.HTTPMethod = [NSString stringWithUTF8String:method];
    request.cachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    const int timeout = timeoutMs > 0 ? timeoutMs : 15000;
    request.timeoutInterval = timeout / 1000.0;
    if (headers && *headers) {
      NSString *all = [NSString stringWithUTF8String:headers];
      NSCharacterSet *trim = [NSCharacterSet whitespaceCharacterSet];
      for (NSString *line in [all componentsSeparatedByString:@"\n"]) {
        NSRange colon = [line rangeOfString:@":"];
        if (colon.location == NSNotFound) continue;
        NSString *name = [[line substringToIndex:colon.location] stringByTrimmingCharactersInSet:trim];
        NSString *value =
            [[line substringFromIndex:colon.location + 1] stringByTrimmingCharactersInSet:trim];
        if (name.length) [request setValue:value forHTTPHeaderField:name];
      }
    }
    if (body && bodyLength > 0) request.HTTPBody = [NSData dataWithBytes:body length:bodyLength];

    __block NSData *responseData = nil;
    __block NSHTTPURLResponse *httpResponse = nil;
    __block NSError *requestError = nil;
    dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);
    NSURLSessionDataTask *task = [[NSURLSession sharedSession]
        dataTaskWithRequest:request
                  completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
                    responseData = data;
                    requestError = error;
                    if ([response isKindOfClass:[NSHTTPURLResponse class]]) {
                      httpResponse = (NSHTTPURLResponse *)response;
                    }
                    dispatch_semaphore_signal(semaphore);
                  }];
    [task resume];
    const long waited = dispatch_semaphore_wait(
        semaphore, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(timeout + 5000) * NSEC_PER_MSEC));
    if (waited != 0) {
      [task cancel];
      if (outError) *outError = strdup("request timed out");
      return -1;
    }
    if (requestError || !httpResponse) {
      NSString *message = requestError.localizedDescription ?: @"request failed";
      if (outError) *outError = strdup(message.UTF8String ?: "request failed");
      return -1;
    }
    if (outStatus) *outStatus = (int)httpResponse.statusCode;
    if (outHeaders) {
      NSMutableArray<NSString *> *lines = [NSMutableArray array];
      [httpResponse.allHeaderFields enumerateKeysAndObjectsUsingBlock:^(id key, id value, BOOL *stop) {
        (void)stop;
        NSString *name = [[key description] lowercaseString];
        [lines addObject:[NSString stringWithFormat:@"%@: %@", name, [value description]]];
      }];
      NSString *joined = [lines componentsJoinedByString:@"\n"];
      *outHeaders = strdup(joined.UTF8String ?: "");
    }
    if (outBody) {
      const size_t length = responseData.length;
      char *buffer = (char *)malloc(length ? length : 1);
      if (length && buffer) memcpy(buffer, responseData.bytes, length);
      *outBody = buffer;
      if (outBodyLength) *outBodyLength = length;
    } else if (outBodyLength) {
      *outBodyLength = 0;
    }
    return 0;
  }
}

extern "C" void u1_ios_http_free(char *text) {
  free(text);
}

extern "C" int u1_ios_custom_asset(const char *relativePath, const char *data, size_t size,
                                   char **outUrl, char **outError) {
  @autoreleasepool {
    if (!relativePath || !*relativePath) {
      if (outError) *outError = strdup("invalid path");
      return 0;
    }
    NSString *relative = [NSString stringWithUTF8String:relativePath];
    NSString *name = relative.lastPathComponent;
    if (!name.length) {
      if (outError) *outError = strdup("invalid file name");
      return 0;
    }
    NSFileManager *manager = [NSFileManager defaultManager];
    NSString *bundle = [NSBundle mainBundle].resourcePath;
    NSString *documents =
        [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES)
            firstObject];
    NSMutableArray<NSString *> *directories = [NSMutableArray array];
    if (bundle.length) {
      [directories addObject:[bundle stringByAppendingPathComponent:@"unitedone"]];
      [directories addObject:[bundle stringByAppendingPathComponent:@"content/unitedone"]];
    }
    if (documents.length) {
      [directories addObject:[documents stringByAppendingPathComponent:@"UnitedOne/content"]];
      [directories addObject:[documents stringByAppendingPathComponent:@"content/unitedone"]];
    }
    NSData *payload = [NSData dataWithBytes:data ? data : "" length:size];
    for (NSString *directory in directories) {
      if (![manager createDirectoryAtPath:directory
                              withIntermediateDirectories:YES
                                               attributes:nil
                                                    error:nil]) {
        continue;
      }
      NSString *destination = [directory stringByAppendingPathComponent:name];
      if ([payload writeToFile:destination atomically:YES]) {
        if (outUrl) {
          NSString *url = [@"rbxasset://unitedone/" stringByAppendingString:name];
          *outUrl = strdup(url.UTF8String ?: "");
        }
        return 1;
      }
    }
    if (outError) *outError = strdup("could not write the content file");
    return 0;
  }
}
