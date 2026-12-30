#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

extern NSErrorDomain const U1ErrorDomain;

/// Objective-C wrapper around the UnitedOne C API for the iOS app / injected dylib.
@interface U1Context : NSObject

+ (instancetype)context;

/// Applies a JSON offset set on top of the built-in table (call before attaching).
- (BOOL)loadOffsetsJSON:(NSString *)json error:(NSError **)error;
- (nullable NSString *)offsetsJSON;

/// Attach inside the injected process (recommended on iOS).
- (BOOL)attachInProcessWithError:(NSError **)error;
/// Attach to an external pid (not supported on iOS; kept for parity with Android/Windows).
- (BOOL)attachToPID:(int)pid error:(NSError **)error;

@property (readonly, nonatomic, getter=isAttached) BOOL attached;
@property (readonly, nonatomic) uint64_t mainBase;
@property (readonly, nonatomic) uint64_t dataModelAddress;
@property (readonly, nonatomic) uint64_t scriptContextAddress;
@property (readonly, nonatomic) int64_t placeId;
@property (readonly, nonatomic) BOOL gameLoaded;

- (nullable NSString *)instanceName:(uint64_t)instance;
- (uint64_t)instanceParent:(uint64_t)instance;
- (NSArray<NSNumber *> *)childrenOf:(uint64_t)instance;
- (uint64_t)findFirstChild:(uint64_t)instance
                      name:(NSString *)name
                 recursive:(BOOL)recursive;

- (NSInteger)taskJobCount;
- (nullable NSString *)taskJobNameAtIndex:(NSInteger)index;

/// Executes Luau source in the game VM. Returns nil on success or an error message.
- (nullable NSString *)execute:(NSString *)source
                     chunkName:(nullable NSString *)chunkName
                         error:(NSError **)error;

- (BOOL)setIdentity:(int)identity;
- (int)identity;

- (BOOL)setWorkspace:(NSString *)directory error:(NSError **)error;
- (nullable NSString *)readFile:(NSString *)path error:(NSError **)error;
- (BOOL)writeFile:(NSString *)path
             data:(NSString *)data
           append:(BOOL)append
            error:(NSError **)error;
- (BOOL)deleteFile:(NSString *)path error:(NSError **)error;
- (BOOL)makeFolder:(NSString *)path error:(NSError **)error;
- (BOOL)deleteFolder:(NSString *)path error:(NSError **)error;
- (BOOL)fileExists:(NSString *)path isFolder:(nullable BOOL *)isFolder;
- (nullable NSArray<NSString *> *)listFiles:(NSString *)path error:(NSError **)error;

- (BOOL)setClipboard:(NSString *)text error:(NSError **)error;
- (nullable NSString *)clipboard;

@end

NS_ASSUME_NONNULL_END
