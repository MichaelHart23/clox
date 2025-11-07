#ifndef clox_value_h
#define clox_value_h

#include <string.h>
#include "common.h"

typedef struct Obj Obj;
typedef struct ObjString ObjString;

#ifdef NAN_BOXING
#define SIGN_BIT ((uint64_t)0x8000000000000000)//sign位是1，后面的13位是QNAN，就是obj*
#define QNAN     ((uint64_t)0x7ffc000000000000)//所有的指数位(11)，静默NAN位，额外的一个用来规避英特尔值的位
#define TAG_NIL   1 // 01.
#define TAG_FALSE 2 // 10.
#define TAG_TRUE  3 // 11.
//用最低的两位来表示NIL，TRUE，FALSE

typedef uint64_t Value;

#define IS_BOOL(value)      (((value) | 1) == TRUE_VAL)
#define IS_NIL(value)       ((value) == NIL_VAL)
#define IS_NUMBER(value)    (((value) & QNAN) != QNAN)
#define IS_OBJ(value) \
    (((value) & (QNAN | SIGN_BIT)) == (QNAN | SIGN_BIT))
//检查前14位

#define AS_BOOL(value)      ((value) == TRUE_VAL) //传入的value需要是lox的bool值
#define AS_NUMBER(value)    valueToNum(value)
#define AS_OBJ(value) \
    ((Obj*)(uintptr_t)((value) & ~(SIGN_BIT | QNAN))) //传入的value需要满足lox的指针形式
//把前14位屏蔽掉就是指针

#define BOOL_VAL(b)     ((b) ? TRUE_VAL : FALSE_VAL) //将c语言的bool值转化为lox的bool值
#define FALSE_VAL       ((Value)(uint64_t)(QNAN | TAG_FALSE))
#define TRUE_VAL        ((Value)(uint64_t)(QNAN | TAG_TRUE))
#define NIL_VAL         ((Value)(uint64_t)(QNAN | TAG_NIL))
#define NUMBER_VAL(num) numToValue(num)  //将double转化为value(即unsigned long)，如果直接在数前面直接加上
//(unit64_t)进行强制类型转化的话，编译器不会把bits原封不动的复制过去，而是在保证值的大小不变的基础上进行转化，
//所以需要memcpy函数
#define OBJ_VAL(obj) \   
    (Value)(SIGN_BIT | QNAN | (uint64_t)(uintptr_t)(obj))
//由于一般指针只有后48位有效，前16位为0，把后48为和标志着值为指针的前16位混合在一起就好了

static inline double valueToNum(Value value) {
  double num;
  memcpy(&num, &value, sizeof(Value));
  return num;
}

static inline Value numToValue(double num) { //实际上，编译器会优化掉这个操作，并不会真正调用memcpy
  Value value;                               //
  memcpy(&value, &num, sizeof(double));
  return value;
}
#else

typedef enum {
  VAL_BOOL,
  VAL_NIL, 
  VAL_NUMBER,
  VAL_OBJ
} ValueType;

typedef struct {
  ValueType type;
  union {
    bool boolean;
    double number;
    Obj* obj;
  } as; 
} Value;

#define IS_BOOL(value)    ((value).type == VAL_BOOL)
#define IS_NIL(value)     ((value).type == VAL_NIL)
#define IS_NUMBER(value)  ((value).type == VAL_NUMBER)
#define IS_OBJ(value)     ((value).type == VAL_OBJ)

#define AS_BOOL(value)    ((value).as.boolean)
#define AS_NUMBER(value)  ((value).as.number) //返回Value的double类型
#define AS_OBJ(value)     ((value).as.obj)    //返回Value的obj指针

//根据传入的原始数据构建Value结构体
#define BOOL_VAL(value)   ((Value){VAL_BOOL, {.boolean = value}})
#define NIL_VAL           ((Value){VAL_NIL, {.number = 0}})
#define NUMBER_VAL(value) ((Value){VAL_NUMBER, {.number = value}})
#define OBJ_VAL(object)   ((Value){VAL_OBJ, {.obj = (Obj*)object}})

#endif

typedef struct {
  int capacity;
  int count;
  Value* values;
} ValueArray;
bool valuesEqual(Value a, Value b);
void initValueArray(ValueArray* array);
void writeValueArray(ValueArray* array, Value value);
void freeValueArray(ValueArray* array);
void printValue(Value value);

#endif