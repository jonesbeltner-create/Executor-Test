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

extern "C" int u1_platform_clipboard_set(const char *text) {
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

extern "C" char *u1_platform_clipboard_get(void) {
  __block NSString *value = nil;
  u1RunOnMain(^{
    value = [UIPasteboard generalPasteboard].string;
  });
  if (!value) return nullptr;
  const char *utf8 = value.UTF8String;
  return utf8 ? strdup(utf8) : nullptr;
}

extern "C" void u1_platform_clipboard_free(char *text) {
  free(text);
}

extern "C" int u1_platform_is_active(void) {
  __block BOOL active = NO;
  u1RunOnMain(^{
    active = [UIApplication sharedApplication].applicationState == UIApplicationStateActive;
  });
  return active ? 1 : 0;
}

extern "C" void u1_ios_log_line(const char *text) {
  @autoreleasepool {
    NSString *line = text ? [NSString stringWithUTF8String:text] : @"";
    if (line.length == 0) return;
    appendConsoleLog(line);
  }
}

extern "C" char *u1_platform_console_log(void) {
  @autoreleasepool {
    NSData *data = [NSData dataWithContentsOfFile:consoleLogPath()];
    if (!data) return strdup("");
    const NSUInteger limit = 16384;
    if (data.length > limit) data = [data subdataWithRange:NSMakeRange(data.length - limit, limit)];
    NSString *text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    const char *utf8 = text ? text.UTF8String : "";
    return strdup(utf8 ? utf8 : "");
  }
}

extern "C" void u1_platform_console_write(int kind, const char *text) {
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

extern "C" void u1_platform_console_clear(void) {
  @autoreleasepool {
    NSString *path = consoleLogPath();
    [[NSFileManager defaultManager] createFileAtPath:path contents:[NSData data] attributes:nil];
  }
}

extern "C" void u1_platform_console_name(const char *name) {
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

extern "C" void u1_platform_messagebox(const char *text, const char *title) {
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

extern "C" int u1_platform_http_request(const char *method, const char *url, const char *headers,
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

extern "C" void u1_platform_http_free(char *text) {
  free(text);
}

extern "C" int u1_platform_custom_asset(const char *relativePath, const char *data, size_t size,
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

// ----------------------------------------------------------- drawing layer --
//
// Drawing.new creates shapes in the Lua environment; every property change is
// forwarded here as text and rendered by a transparent overlay view attached
// to the Roblox key window. The overlay never receives touches.

@interface U1DrawingShape : NSObject
@property (nonatomic, copy) NSString *type;
@property (nonatomic, assign) BOOL visible;
@property (nonatomic, strong) UIColor *color;
@property (nonatomic, assign) CGPoint position;
@property (nonatomic, assign) CGSize size;
@property (nonatomic, assign) CGFloat thickness;
@property (nonatomic, assign) CGFloat transparency;
@property (nonatomic, assign) CGFloat zindex;
@property (nonatomic, assign) BOOL filled;
@property (nonatomic, copy) NSString *text;
@property (nonatomic, assign) int font;
@property (nonatomic, assign) CGFloat fontSize;
@property (nonatomic, assign) BOOL center;
@property (nonatomic, assign) BOOL outline;
@property (nonatomic, strong) UIColor *outlineColor;
@property (nonatomic, assign) CGPoint from;
@property (nonatomic, assign) CGPoint to;
@property (nonatomic, assign) CGPoint pointA;
@property (nonatomic, assign) CGPoint pointB;
@property (nonatomic, assign) CGPoint pointC;
@property (nonatomic, assign) CGPoint pointD;
@property (nonatomic, assign) CGFloat radius;
@property (nonatomic, copy) NSString *data;
@property (nonatomic, strong) UIImage *image;
@property (nonatomic, assign) BOOL imageRequested;
@end

@implementation U1DrawingShape
- (instancetype)init {
  if ((self = [super init])) {
    _visible = YES;
    _color = [UIColor whiteColor];
    _outlineColor = [UIColor blackColor];
    _thickness = 1;
    _zindex = 1;
    _filled = YES;
    _fontSize = 14;
  }
  return self;
}
@end

static UIColor *u1_parse_color(const char *text, UIColor *fallback) {
  if (!text) return fallback;
  double r = 0, g = 0, b = 0;
  if (sscanf(text, "%lf,%lf,%lf", &r, &g, &b) != 3) return fallback;
  return [UIColor colorWithRed:r green:g blue:b alpha:1.0];
}

static CGPoint u1_parse_point(const char *text, CGPoint fallback) {
  if (!text) return fallback;
  double x = 0, y = 0;
  if (sscanf(text, "%lf,%lf", &x, &y) != 2) return fallback;
  return CGPointMake(x, y);
}

static CGFloat u1_parse_number(const char *text) {
  return text ? (CGFloat)atof(text) : 0;
}

@interface U1DrawView : UIView
@property (nonatomic, strong) NSMutableDictionary<NSNumber *, U1DrawingShape *> *shapes;
@property (nonatomic, assign) BOOL dirty;
@end

@implementation U1DrawView
- (instancetype)initWithFrame:(CGRect)frame {
  if ((self = [super initWithFrame:frame])) {
    _shapes = [NSMutableDictionary dictionary];
    self.userInteractionEnabled = NO;
    self.opaque = NO;
    self.backgroundColor = [UIColor clearColor];
  }
  return self;
}

- (void)applyShape:(U1DrawingShape *)shape property:(NSString *)name value:(NSString *)value {
  const char *text = value.UTF8String ?: "";
  if ([name isEqualToString:@"Visible"]) {
    shape.visible = text[0] == '1';
  } else if ([name isEqualToString:@"Color"]) {
    shape.color = u1_parse_color(text, shape.color);
  } else if ([name isEqualToString:@"OutlineColor"]) {
    shape.outlineColor = u1_parse_color(text, shape.outlineColor);
  } else if ([name isEqualToString:@"Position"]) {
    shape.position = u1_parse_point(text, shape.position);
  } else if ([name isEqualToString:@"Size"]) {
    if ([shape.type isEqualToString:@"Text"]) {
      shape.fontSize = u1_parse_number(text);
    } else {
      const CGPoint size = u1_parse_point(text, CGPointMake(shape.size.width, shape.size.height));
      shape.size = CGSizeMake(size.x, size.y);
    }
  } else if ([name isEqualToString:@"From"]) {
    shape.from = u1_parse_point(text, shape.from);
  } else if ([name isEqualToString:@"To"]) {
    shape.to = u1_parse_point(text, shape.to);
  } else if ([name isEqualToString:@"PointA"]) {
    shape.pointA = u1_parse_point(text, shape.pointA);
  } else if ([name isEqualToString:@"PointB"]) {
    shape.pointB = u1_parse_point(text, shape.pointB);
  } else if ([name isEqualToString:@"PointC"]) {
    shape.pointC = u1_parse_point(text, shape.pointC);
  } else if ([name isEqualToString:@"PointD"]) {
    shape.pointD = u1_parse_point(text, shape.pointD);
  } else if ([name isEqualToString:@"Thickness"]) {
    shape.thickness = u1_parse_number(text);
  } else if ([name isEqualToString:@"Transparency"]) {
    shape.transparency = u1_parse_number(text);
  } else if ([name isEqualToString:@"ZIndex"]) {
    shape.zindex = u1_parse_number(text);
  } else if ([name isEqualToString:@"Radius"]) {
    shape.radius = u1_parse_number(text);
  } else if ([name isEqualToString:@"Filled"]) {
    shape.filled = text[0] == '1';
  } else if ([name isEqualToString:@"Center"]) {
    shape.center = text[0] == '1';
  } else if ([name isEqualToString:@"Outline"]) {
    shape.outline = text[0] == '1';
  } else if ([name isEqualToString:@"Font"]) {
    shape.font = (int)u1_parse_number(text);
  } else if ([name isEqualToString:@"Text"]) {
    shape.text = value;
  } else if ([name isEqualToString:@"Data"]) {
    shape.data = value;
    shape.image = nil;
    shape.imageRequested = NO;
    [self requestImageForShape:shape];
  }
  self.dirty = YES;
}

- (void)requestImageForShape:(U1DrawingShape *)shape {
  if (shape.imageRequested) return;
  NSString *data = shape.data;
  if (!data.length) return;
  if ([data hasPrefix:@"rbxasset://unitedone/"] || [data hasPrefix:@"rbxasset://content/unitedone/"]) {
    NSString *name = data.lastPathComponent;
    NSFileManager *manager = [NSFileManager defaultManager];
    NSString *bundle = [NSBundle mainBundle].resourcePath;
    NSString *documents =
        [NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES)
            firstObject];
    NSArray<NSString *> *candidates = @[
      [bundle stringByAppendingPathComponent:[@"unitedone/" stringByAppendingString:name]],
      [documents stringByAppendingPathComponent:
                     [@"UnitedOne/content/" stringByAppendingString:name]]
    ];
    for (NSString *path in candidates) {
      if ([manager fileExistsAtPath:path]) {
        shape.image = [UIImage imageWithContentsOfFile:path];
        shape.imageRequested = YES;
        self.dirty = YES;
        return;
      }
    }
    return;
  }
  NSString *urlString = nil;
  if ([data hasPrefix:@"http://"] || [data hasPrefix:@"https://"]) {
    urlString = data;
  } else {
    NSString *digits = data;
    if ([digits hasPrefix:@"rbxassetid://"]) digits = [digits substringFromIndex:13];
    NSCharacterSet *nonDigits = [[NSCharacterSet decimalDigitCharacterSet] invertedSet];
    if (digits.length && [digits rangeOfCharacterFromSet:nonDigits].location == NSNotFound) {
      urlString = [NSString stringWithFormat:
          @"https://www.roblox.com/asset-thumbnail/image?assetId=%@&width=420&height=420&format=png",
          digits];
    }
  }
  if (!urlString.length) return;
  shape.imageRequested = YES;
  NSURL *url = [NSURL URLWithString:urlString];
  if (!url) return;
  __weak U1DrawingShape *weakShape = shape;
  __weak U1DrawView *weakView = self;
  NSURLSessionDataTask *task =
      [[NSURLSession sharedSession] dataTaskWithURL:url
                                  completionHandler:^(NSData *data, NSURLResponse *response,
                                                      NSError *error) {
                                    if (!data || error) return;
                                    UIImage *image = [UIImage imageWithData:data];
                                    if (!image) return;
                                    dispatch_async(dispatch_get_main_queue(), ^{
                                      U1DrawingShape *strongShape = weakShape;
                                      U1DrawView *strongView = weakView;
                                      if (!strongShape || !strongView) return;
                                      strongShape.image = image;
                                      strongView.dirty = YES;
                                    });
                                  }];
  [task resume];
}

- (void)drawRect:(CGRect)rect {
  CGContextRef ctx = UIGraphicsGetCurrentContext();
  if (!ctx) return;
  NSArray<NSNumber *> *keys = [self.shapes.allKeys
      sortedArrayUsingComparator:^NSComparisonResult(NSNumber *a, NSNumber *b) {
        U1DrawingShape *sa = self.shapes[a];
        U1DrawingShape *sb = self.shapes[b];
        if (sa.zindex < sb.zindex) return NSOrderedAscending;
        if (sa.zindex > sb.zindex) return NSOrderedDescending;
        return [a compare:b];
      }];
  for (NSNumber *key in keys) {
    U1DrawingShape *s = self.shapes[key];
    if (!s.visible) continue;
    const CGFloat alpha = MAX(0.0, MIN(1.0, 1.0 - s.transparency));
    if (alpha <= 0.0) continue;
    UIColor *color = [s.color colorWithAlphaComponent:alpha];
    CGContextSaveGState(ctx);
    CGContextSetAlpha(ctx, alpha);
    if ([s.type isEqualToString:@"Square"]) {
      const CGRect box = CGRectMake(s.position.x, s.position.y, s.size.width, s.size.height);
      if (s.filled) {
        CGContextSetFillColorWithColor(ctx, color.CGColor);
        CGContextFillRect(ctx, box);
      } else {
        CGContextSetStrokeColorWithColor(ctx, color.CGColor);
        CGContextSetLineWidth(ctx, MAX(0.5, s.thickness));
        const CGFloat inset = MAX(0.5, s.thickness) / 2.0;
        CGContextStrokeRect(ctx, CGRectInset(box, inset, inset));
      }
    } else if ([s.type isEqualToString:@"Line"]) {
      CGContextSetStrokeColorWithColor(ctx, color.CGColor);
      CGContextSetLineWidth(ctx, MAX(0.5, s.thickness));
      CGContextMoveToPoint(ctx, s.from.x, s.from.y);
      CGContextAddLineToPoint(ctx, s.to.x, s.to.y);
      CGContextStrokePath(ctx);
    } else if ([s.type isEqualToString:@"Circle"]) {
      const CGRect box = CGRectMake(s.position.x - s.radius, s.position.y - s.radius,
                                    s.radius * 2.0, s.radius * 2.0);
      if (s.filled) {
        CGContextSetFillColorWithColor(ctx, color.CGColor);
        CGContextFillEllipseInRect(ctx, box);
      } else {
        CGContextSetStrokeColorWithColor(ctx, color.CGColor);
        CGContextSetLineWidth(ctx, MAX(0.5, s.thickness));
        const CGFloat inset = MAX(0.5, s.thickness) / 2.0;
        CGContextStrokeEllipseInRect(ctx, CGRectInset(box, inset, inset));
      }
    } else if ([s.type isEqualToString:@"Triangle"] || [s.type isEqualToString:@"Quad"]) {
      CGContextBeginPath(ctx);
      CGContextMoveToPoint(ctx, s.pointA.x, s.pointA.y);
      CGContextAddLineToPoint(ctx, s.pointB.x, s.pointB.y);
      CGContextAddLineToPoint(ctx, s.pointC.x, s.pointC.y);
      if ([s.type isEqualToString:@"Quad"]) {
        CGContextAddLineToPoint(ctx, s.pointD.x, s.pointD.y);
      }
      CGContextClosePath(ctx);
      if (s.filled) {
        CGContextSetFillColorWithColor(ctx, color.CGColor);
        CGContextFillPath(ctx);
      } else {
        CGContextSetStrokeColorWithColor(ctx, color.CGColor);
        CGContextSetLineWidth(ctx, MAX(0.5, s.thickness));
        CGContextStrokePath(ctx);
      }
    } else if ([s.type isEqualToString:@"Text"]) {
      NSString *text = s.text ?: @"";
      if (!text.length) {
        CGContextRestoreGState(ctx);
        continue;
      }
      UIFont *font = nil;
      if (s.font == 3) {
        font = [UIFont monospacedSystemFontOfSize:MAX(1.0, s.fontSize) weight:UIFontWeightRegular];
      } else {
        font = [UIFont systemFontOfSize:MAX(1.0, s.fontSize)];
      }
      NSMutableParagraphStyle *style = [[NSMutableParagraphStyle alloc] init];
      style.alignment = s.center ? NSTextAlignmentCenter : NSTextAlignmentLeft;
      NSMutableDictionary *attributes = [NSMutableDictionary dictionary];
      attributes[NSFontAttributeName] = font;
      attributes[NSParagraphStyleAttributeName] = style;
      if (s.outline) {
        attributes[NSForegroundColorAttributeName] = color;
        attributes[NSStrokeColorAttributeName] = [s.outlineColor colorWithAlphaComponent:alpha];
        attributes[NSStrokeWidthAttributeName] = @(-3.0);
      } else {
        attributes[NSForegroundColorAttributeName] = color;
      }
      CGRect bounds = [text boundingRectWithSize:CGSizeMake(CGFLOAT_MAX, CGFLOAT_MAX)
                                         options:NSStringDrawingUsesLineFragmentOrigin
                                      attributes:attributes
                                         context:nil];
      CGRect box = s.center
                       ? CGRectMake(s.position.x - bounds.size.width / 2.0,
                                    s.position.y - bounds.size.height / 2.0, bounds.size.width,
                                    bounds.size.height)
                       : CGRectMake(s.position.x, s.position.y, bounds.size.width,
                                    bounds.size.height);
      [text drawInRect:box withAttributes:attributes];
    } else if ([s.type isEqualToString:@"Image"]) {
      if (s.image) {
        const CGRect box = CGRectMake(s.position.x, s.position.y, s.size.width, s.size.height);
        [s.image drawInRect:box blendMode:kCGBlendModeNormal alpha:alpha];
      }
    }
    CGContextRestoreGState(ctx);
  }
}
@end

@interface U1DrawTicker : NSObject
@property (nonatomic, weak) U1DrawView *view;
- (void)tick;
@end

@implementation U1DrawTicker
- (void)tick {
  U1DrawView *view = self.view;
  if (!view) return;
  UIWindow *window = nil;
  for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
    if (![scene isKindOfClass:[UIWindowScene class]]) continue;
    for (UIWindow *candidate in ((UIWindowScene *)scene).windows) {
      if (candidate.isKeyWindow) {
        window = candidate;
        break;
      }
    }
    if (window) break;
  }
  if (!window) return;
  if (view.superview != window || window.subviews.lastObject != view) {
    if (view.superview != window) {
      view.frame = window.bounds;
      [window addSubview:view];
    }
    [window bringSubviewToFront:view];
  }
  if (view.dirty) {
    view.dirty = NO;
    [view setNeedsDisplay];
  }
}
@end

static U1DrawView *gDrawView = nil;
static CADisplayLink *gDrawLink = nil;
static U1DrawTicker *gDrawTicker = nil;

static U1DrawView *u1_ensure_draw_view(void) {
  if (gDrawView) return gDrawView;
  gDrawView = [[U1DrawView alloc] initWithFrame:CGRectZero];
  gDrawTicker = [[U1DrawTicker alloc] init];
  gDrawTicker.view = gDrawView;
  gDrawLink = [CADisplayLink displayLinkWithTarget:gDrawTicker selector:@selector(tick)];
  gDrawLink.preferredFramesPerSecond = 60;
  [gDrawLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
  return gDrawView;
}

extern "C" void u1_platform_draw_create(int id, const char *type) {
  @autoreleasepool {
    NSString *typeName = type ? [NSString stringWithUTF8String:type] : @"Square";
    dispatch_async(dispatch_get_main_queue(), ^{
      U1DrawView *view = u1_ensure_draw_view();
      U1DrawingShape *shape = [[U1DrawingShape alloc] init];
      shape.type = typeName;
      view.shapes[@(id)] = shape;
      view.dirty = YES;
    });
  }
}

extern "C" void u1_platform_draw_update(int id, const char *property, const char *value) {
  @autoreleasepool {
    NSString *name = property ? [NSString stringWithUTF8String:property] : @"";
    NSString *text = value ? [NSString stringWithUTF8String:value] : @"";
    dispatch_async(dispatch_get_main_queue(), ^{
      U1DrawView *view = u1_ensure_draw_view();
      U1DrawingShape *shape = view.shapes[@(id)];
      if (!shape) return;
      [view applyShape:shape property:name value:text];
    });
  }
}

extern "C" void u1_platform_draw_destroy(int id) {
  @autoreleasepool {
    dispatch_async(dispatch_get_main_queue(), ^{
      U1DrawView *view = gDrawView;
      if (!view) return;
      [view.shapes removeObjectForKey:@(id)];
      view.dirty = YES;
    });
  }
}

// -------------------------------------------------------------- websocket --

@interface U1Socket : NSObject <NSURLSessionWebSocketDelegate>
@property (nonatomic, assign) int socketId;
@property (nonatomic, strong) NSURLSession *session;
@property (nonatomic, strong) NSURLSessionWebSocketTask *task;
@property (nonatomic, assign) BOOL closed;
@end

static NSMutableDictionary<NSNumber *, U1Socket *> *gSockets = nil;
static NSMutableArray<NSDictionary *> *gSocketEvents = nil;

static void u1_ws_push_event(int socketId, int kind, NSString *payload) {
  @synchronized (gSocketEvents) {
    if (!gSocketEvents) gSocketEvents = [NSMutableArray array];
    if (gSocketEvents.count >= 256) return;
    [gSocketEvents addObject:@{
      @"id" : @(socketId),
      @"kind" : @(kind),
      @"payload" : payload ?: @""
    }];
  }
}

@implementation U1Socket
- (void)receiveNext {
  if (self.closed || !self.task) return;
  __weak U1Socket *weakSelf = self;
  [self.task receiveMessageWithCompletionHandler:^(
                  NSURLSessionWebSocketMessage *_Nullable message, NSError *_Nullable error) {
    U1Socket *strongSelf = weakSelf;
    if (!strongSelf) return;
    if (error || !message) {
      [strongSelf markClosed];
      return;
    }
    if (message.type == NSURLSessionWebSocketMessageTypeString) {
      u1_ws_push_event(strongSelf.socketId, 0, message.string ?: @"");
    } else if (message.data) {
      u1_ws_push_event(strongSelf.socketId, 0,
                       [message.data base64EncodedStringWithOptions:0] ?: @"");
    }
    [strongSelf receiveNext];
  }];
}

- (void)markClosed {
  if (self.closed) return;
  self.closed = YES;
  u1_ws_push_event(self.socketId, 1, @"");
}

- (void)URLSession:(NSURLSession *)session
    webSocketTask:(NSURLSessionWebSocketTask *)webSocketTask
    didOpenWithProtocol:(NSString *)protocol {
}

- (void)URLSession:(NSURLSession *)session
    webSocketTask:(NSURLSessionWebSocketTask *)webSocketTask
    didCloseWithCode:(NSURLSessionWebSocketCloseCode)closeCode
              reason:(NSData *)reason {
  [self markClosed];
}

- (void)URLSession:(NSURLSession *)session
    task:(NSURLSessionTask *)task
    didCompleteWithError:(NSError *)error {
  if (error) [self markClosed];
}
@end

extern "C" int u1_platform_ws_open(const char *url, char **outError) {
  @autoreleasepool {
    NSString *text = url ? [NSString stringWithUTF8String:url] : nil;
    if (text.length == 0) {
      if (outError) *outError = strdup("invalid URL");
      return 0;
    }
    NSURL *nsurl = [NSURL URLWithString:text];
    NSString *scheme = nsurl.scheme.lowercaseString;
    if (!nsurl || nsurl.host.length == 0 ||
        !([scheme isEqualToString:@"ws"] || [scheme isEqualToString:@"wss"])) {
      if (outError) *outError = strdup("invalid URL (expected ws:// or wss://)");
      return 0;
    }
    static int nextSocketId = 0;
    const int socketId = ++nextSocketId;
    U1Socket *socket = [[U1Socket alloc] init];
    socket.socketId = socketId;
    NSURLSessionConfiguration *config = [NSURLSessionConfiguration defaultSessionConfiguration];
    config.timeoutIntervalForRequest = 30;
    NSOperationQueue *queue = [[NSOperationQueue alloc] init];
    queue.maxConcurrentOperationCount = 1;
    socket.session = [NSURLSession sessionWithConfiguration:config
                                                   delegate:socket
                                              delegateQueue:queue];
    @try {
      socket.task = [socket.session webSocketTaskWithURL:nsurl];
    } @catch (NSException *exception) {
      [socket.session invalidateAndCancel];
      if (outError) *outError = strdup(exception.reason.UTF8String ?: "could not create the socket");
      return 0;
    }
    if (!socket.task) {
      [socket.session invalidateAndCancel];
      if (outError) *outError = strdup("could not create the socket");
      return 0;
    }
    @synchronized (gSockets) {
      if (!gSockets) gSockets = [NSMutableDictionary dictionary];
      gSockets[@(socketId)] = socket;
    }
    [socket.task resume];
    [socket receiveNext];
    return socketId;
  }
}

extern "C" int u1_platform_ws_send(int id, const char *data, size_t length) {
  @autoreleasepool {
    U1Socket *socket = nil;
    @synchronized (gSockets) { socket = gSockets[@(id)]; }
    if (!socket || socket.closed) return 0;
    NSString *text = [[NSString alloc] initWithBytes:data ? data : "" length:length
                                            encoding:NSUTF8StringEncoding];
    if (!text) return 0;
    __weak U1Socket *weakSocket = socket;
    [socket.task
        sendMessage:[[NSURLSessionWebSocketMessage alloc] initWithString:text]
  completionHandler:^(NSError *_Nullable error) {
    if (error) {
      U1Socket *strongSocket = weakSocket;
      if (strongSocket) [strongSocket markClosed];
    }
  }];
    return 1;
  }
}

extern "C" void u1_platform_ws_close(int id) {
  @autoreleasepool {
    U1Socket *socket = nil;
    @synchronized (gSockets) {
      socket = gSockets[@(id)];
      if (socket) [gSockets removeObjectForKey:@(id)];
    }
    if (!socket) return;
    [socket markClosed];
    [socket.task cancelWithCloseCode:NSURLSessionWebSocketCloseCodeNormalClosure reason:nil];
    [socket.session finishTasksAndInvalidate];
  }
}

extern "C" int u1_platform_ws_poll(int *outId, int *outKind, char **outPayload) {
  @autoreleasepool {
    NSDictionary *event = nil;
    @synchronized (gSocketEvents) {
      if (gSocketEvents.count == 0) return 0;
      event = gSocketEvents.firstObject;
      [gSocketEvents removeObjectAtIndex:0];
    }
    if (outId) *outId = [event[@"id"] intValue];
    if (outKind) *outKind = [event[@"kind"] intValue];
    if (outPayload) {
      NSString *payload = event[@"payload"] ?: @"";
      *outPayload = strdup(payload.UTF8String ?: "");
    }
    return 1;
  }
}
