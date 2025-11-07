#ifndef clox_object_h
#define clox_object_h

#include "common.h"
#include "value.h"
#include "chunk.h"
#include "table.h"

#define OBJ_TYPE(value)        (AS_OBJ(value)->type) //传入一个Value，获取value的obj指针，返回其类型

#define IS_BOUND_METHOD(value) isObjType(value, OBJ_BOUND_METHOD)
#define IS_CLASS(value)        isObjType(value, OBJ_CLASS)
#define IS_CLOSURE(value)      isObjType(value, OBJ_CLOSURE)
#define IS_FUNCTION(value)     isObjType(value, OBJ_FUNCTION)
#define IS_INSTANCE(value)     isObjType(value, OBJ_INSTANCE)
#define IS_NATIVE(value)       isObjType(value, OBJ_NATIVE)
#define IS_STRING(value)       isObjType(value, OBJ_STRING)

#define AS_BOUND_METHOD(value) ((ObjBoundMethod*)AS_OBJ(value))
#define AS_CLASS(value)        ((ObjClass*)AS_OBJ(value))
#define AS_CLOSURE(value)      ((ObjClosure*)AS_OBJ(value))
#define AS_FUNCTION(value)     ((ObjFunction*)AS_OBJ(value))
#define AS_INSTANCE(value)     ((ObjInstance*)AS_OBJ(value))
#define AS_NATIVE(value) \
    (((ObjNative*)AS_OBJ(value))->function)
#define AS_STRING(value)       ((ObjString*)AS_OBJ(value)) //传入一个Value结构体对象，获取Value的obj指针字段，将其转换为ObjString*并返回
#define AS_CSTRING(value)      (((ObjString*)AS_OBJ(value))->chars)  //返回ObjString结构体对象的成员（c原始字符指针）

//Obj类型枚举
typedef enum {
  OBJ_BOUND_METHOD,
  OBJ_CLASS,
  OBJ_CLOSURE,
  OBJ_FUNCTION,
  OBJ_INSTANCE,
  OBJ_NATIVE,
  OBJ_STRING,
  OBJ_UPVALUE
} ObjType;

struct Obj {
  ObjType type;
  bool isMarked;        //在垃圾回收中表示该obj是否被标记
  struct Obj* next;    //垃圾回收用，作用是让虚拟机能以链表的形式掌握所有在堆中分配的内存
};

typedef struct {
  Obj obj;   
  int arity;   //参数数量
  int upvalueCount;  //上值数量
  Chunk chunk; //字节码
  ObjString* name; //函数名字符串
} ObjFunction;

typedef Value (*NativeFn)(int argCount, Value* args);

typedef struct {
  Obj obj;
  NativeFn function;
} ObjNative;

struct ObjString {
  Obj obj;   //模拟继承
  int length;
  char* chars;    //c原始字符串
  uint32_t hash;  //字符串的哈希码
};

//upvalue的运行时表示
typedef struct ObjUpvalue {
  Obj obj;
  Value* location;  //指向上值在栈中的位置，或其在堆中的位置
  Value closed;
  struct ObjUpvalue* next; //用于维护开放上值(即仍在栈上的上值)链表
} ObjUpvalue;

//所有的function，无论是不是closure，都用closure来表示，就好像function是closure的特殊情况
typedef struct {
  Obj obj;
  ObjFunction* function;
  ObjUpvalue** upvalues; //不同闭包有着不同的上值数量，该指针指向一个动态分配的指针数组，数组中的每个指针指向一个上值
  int upvalueCount;
} ObjClosure;

typedef struct {
  Obj obj;
  ObjString* name;
  Table methods;
} ObjClass;

typedef struct {
  Obj obj;
  ObjClass* klass;  //该实例属于哪个类
  Table fields;     //该类的成员（字段），lox允许在允许时自由的向实例中添加字段
} ObjInstance;

/*该结构体存在是为了处理以下情况
  var func = instance.method;
  func();

*/
typedef struct {
  Obj obj;
  Value receiver;  //方法绑定的instance
  ObjClosure* method;
} ObjBoundMethod;  //当用户访问一个方法时，运行时虚拟机创建这么一个对象，以确定该方法绑定哪个instance


ObjBoundMethod* newBoundMethod(Value receiver,
                               ObjClosure* method);
ObjClosure* newClosure(ObjFunction* function);
ObjFunction* newFunction();
ObjInstance* newInstance(ObjClass* klass);
ObjNative* newNative(NativeFn function);
ObjClass* newClass(ObjString* name);

ObjString* takeString(char* chars, int length);
ObjString* copyString(const char* chars, int length);
ObjUpvalue* newUpvalue(Value* slot);
void printObject(Value value);
static inline bool isObjType(Value value, ObjType type) {
  return IS_OBJ(value) && AS_OBJ(value)->type == type;
}

#endif