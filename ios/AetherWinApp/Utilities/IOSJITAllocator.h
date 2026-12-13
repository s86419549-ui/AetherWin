#import <Foundation/Foundation.h>
#include <stddef.h>

NS_ASSUME_NONNULL_BEGIN

@interface IOSJITAllocator : NSObject

@property (nonatomic, readonly) BOOL isCSDebugged;
@property (nonatomic, readonly) BOOL isPoolPrepared;
@property (nonatomic, readonly, nullable) void *rxBase;
@property (nonatomic, readonly, nullable) void *rwBase;
@property (nonatomic, readonly) size_t poolSize;
@property (nonatomic, readonly, copy) NSString *statusSummary;

+ (instancetype)sharedAllocator;

- (BOOL)preparePoolIfNeeded;

@end

NS_ASSUME_NONNULL_END
