#ifndef clox_common_h
#define clox_common_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NAN_BOXING //nan boxing技术，当double类型位NAN时，有很多未利用的bits，利用他们表示type和bool与obj指针的值
                   //若该flag被定义则运用NAN boxing的形式，否则用之前的结构体表示

#define DEBUG_PRINT_CODE

#define DEBUG_TRACE_EXECUTION

#define DEBUG_STRESS_GC        //垃圾回收的压力测试，该宏若被定义，则会尽可能频繁的垃圾回收

#define DEBUG_LOG_GC          //垃圾回收日志

#define UINT8_COUNT (UINT8_MAX + 1)

#endif