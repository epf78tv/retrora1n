/*
 * Skeuse - iOS 6.1.4 on iPhone SE (1st gen, A9).
 * Copyright (C) 2026  KiwiOnGit
 * Co-authored (this file): Pavel Bibichenko
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 */
// Only the armv7s declarations used by these extensions. Keep host SDK
// headers out of the build so the macOS and Linux objects use the same ABI.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define RTLD_NOW 2
#define RTLD_NOLOAD 0x10
#define RTLD_DEFAULT ((void *)-2)
extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern const char *getprogname(void);
extern int strcmp(const char *, const char *);
extern int memcmp(const void *, const void *, size_t);

typedef const void *CFTypeRef, *CFStringRef, *CFAllocatorRef, *CFPropertyListRef, *CFDictionaryRef, *CFNumberRef;
#define CFSTR(s) ((CFStringRef)__builtin___CFStringMakeConstantString(s))
extern double kCFCoreFoundationVersionNumber;
extern void CFRelease(CFTypeRef);
extern CFPropertyListRef CFPreferencesCopyAppValue(CFStringRef, CFStringRef);
extern long CFStringGetLength(CFStringRef);
extern CFStringRef CFStringCreateCopy(CFAllocatorRef, CFStringRef);
extern unsigned long CFGetTypeID(CFTypeRef);
extern unsigned long CFDictionaryGetTypeID(void);
extern const void *CFDictionaryGetValue(CFDictionaryRef, const void *);
extern unsigned long CFNumberGetTypeID(void);
extern unsigned char CFNumberIsFloatType(CFNumberRef);
extern unsigned char CFEqual(CFTypeRef, CFTypeRef);
extern const struct CFKeyCallbacks kCFTypeDictionaryKeyCallBacks;
extern const struct CFValueCallbacks kCFTypeDictionaryValueCallBacks;
extern CFDictionaryRef CFDictionaryCreate(CFAllocatorRef, const void **, const void **, long,
                                          const struct CFKeyCallbacks *, const struct CFValueCallbacks *);
extern void *CFNotificationCenterGetLocalCenter(void);
extern void CFNotificationCenterPostNotification(void *, CFStringRef, const void *, CFDictionaryRef, unsigned char);

#ifdef __OBJC__
#define nil ((id)0)
typedef unsigned int NSUInteger;
typedef unsigned short unichar;
typedef struct objc_method *Method;
typedef id (*IMP)(id, SEL, ...);
extern id objc_getClass(const char *);
extern SEL sel_registerName(const char *);
extern Method class_getInstanceMethod(Class, SEL);
extern const char *method_getTypeEncoding(Method);
extern IMP method_setImplementation(Method, IMP);
@interface NSObject
+ (Class)class;
- (id)autorelease;
- (void)release;
- (id)copy;
- (signed char)isKindOfClass:(Class)cls;
- (signed char)isEqual:(id)other;
@end
@interface NSString : NSObject
+ (id)stringWithFormat:(NSString *)format, ...;
- (NSUInteger)length;
- (unichar)characterAtIndex:(NSUInteger)i;
- (signed char)hasPrefix:(NSString *)prefix;
- (NSString *)substringFromIndex:(NSUInteger)i;
- (NSString *)lastPathComponent;
- (NSString *)stringByAppendingPathComponent:(NSString *)component;
@end
@interface NSArray : NSObject
- (NSUInteger)count;
- (id)objectAtIndex:(NSUInteger)i;
- (NSUInteger)countByEnumeratingWithState:(void *)state objects:(id *)items count:(NSUInteger)count;
@end
@interface NSDictionary : NSObject
+ (id)dictionaryWithContentsOfFile:(NSString *)path;
- (id)objectForKey:(id)key;
@end
@interface NSProcessInfo : NSObject
@end

typedef unsigned int mach_port_t;
typedef int kern_return_t;
#define MACH_PORT_NULL 0
extern mach_port_t mach_task_self_;
#define mach_task_self() mach_task_self_
extern kern_return_t mach_port_deallocate(mach_port_t, mach_port_t);
struct mach_header;
extern const struct mach_header *_dyld_get_image_header(uint32_t);
extern intptr_t _dyld_get_image_vmaddr_slide(uint32_t);
#else
typedef struct dispatch_queue_s *dispatch_queue_t;
extern struct dispatch_queue_s _dispatch_main_q;
#define dispatch_get_main_queue() (&_dispatch_main_q)
#define DISPATCH_QUEUE_PRIORITY_LOW (-2)
#define DISPATCH_TIME_NOW 0
#define NSEC_PER_SEC 1000000000ULL
extern dispatch_queue_t dispatch_queue_create(const char *, void *);
extern dispatch_queue_t dispatch_get_global_queue(long, unsigned long);
extern uint64_t dispatch_time(uint64_t, int64_t);
extern void dispatch_after(uint64_t, dispatch_queue_t, void (^)(void));
extern void dispatch_async(dispatch_queue_t, void (^)(void));
#endif
