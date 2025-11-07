#include <stdio.h>
#include <string.h>

#include "memory.h"
#include "object.h"
#include "vm.h"
#include "table.h"

#define ALLOCATE_OBJ(type, objectType) \
    (type*)allocateObject(sizeof(type), objectType)
//该宏根据obj的类型来在堆中分配一个obj的空间

//以obj*的方式返回分配的size大小的字节，初始化其中的 obj 结构体成员
static Obj* allocateObject(size_t size, ObjType type) {
  Obj* object = (Obj*)reallocate(NULL, 0, size);
  object->type = type;
  object->isMarked = false;
  //链表插入操作
  object->next = vm.objects;
  vm.objects = object;

  //垃圾回收日志
  #ifdef DEBUG_LOG_GC
  printf("%p allocate %zu for %d\n", (void*)object, size, type);
  #endif

  return object;
}

ObjBoundMethod* newBoundMethod(Value receiver,
                               ObjClosure* method) {
  ObjBoundMethod* bound = ALLOCATE_OBJ(ObjBoundMethod,
                                       OBJ_BOUND_METHOD);
  bound->receiver = receiver;
  bound->method = method;
  return bound;
}

ObjClass* newClass(ObjString* name) {
  ObjClass* klass = ALLOCATE_OBJ(ObjClass, OBJ_CLASS);
  klass->name = name; 
  initTable(&klass->methods);
  return klass;
}

ObjClosure* newClosure(ObjFunction* function) {
  ObjUpvalue** upvalues = ALLOCATE(ObjUpvalue*,
                                   function->upvalueCount);
  for (int i = 0; i < function->upvalueCount; i++) {
    upvalues[i] = NULL;
  }
  ObjClosure* closure = ALLOCATE_OBJ(ObjClosure, OBJ_CLOSURE);
  closure->function = function;
  closure->upvalues = upvalues;
  closure->upvalueCount = function->upvalueCount;
  return closure;
}

ObjFunction* newFunction() {
  ObjFunction* function = ALLOCATE_OBJ(ObjFunction, OBJ_FUNCTION);
  function->arity = 0;
  function->upvalueCount = 0;
  function->name = NULL;
  initChunk(&function->chunk);
  return function;
}

ObjInstance* newInstance(ObjClass* klass) {
  ObjInstance* instance = ALLOCATE_OBJ(ObjInstance, OBJ_INSTANCE);
  instance->klass = klass;
  initTable(&instance->fields);
  return instance;
}

ObjNative* newNative(NativeFn function) {
  ObjNative* native = ALLOCATE_OBJ(ObjNative, OBJ_NATIVE);
  native->function = function;
  return native;
}

//分配objstring的空间，构造objString对象，初始其化成员，返回其指针
static ObjString* allocateString(char* chars, int length, uint32_t hash) {
  ObjString* interned = tableFindString(&vm.strings, chars, length, hash);  //检查内存中是否已经有了该字符串的副本
  if (interned != NULL) return interned;
  ObjString* string = ALLOCATE_OBJ(ObjString, OBJ_STRING);
  string->length = length;
  string->chars = chars;
  string->hash = hash;
  push(OBJ_VAL(string));
  tableSet(&vm.strings, string, NIL_VAL);  //将该字符串插入到vm的哈希表中，键为该字符串，值为空
  pop();
  return string;
}

//哈希函数：获取字符串的哈希码
static uint32_t hashString(const char* key, int length) {
  uint32_t hash = 2166136261u;
  for (int i = 0; i < length; i++) {
    hash ^= (uint8_t)key[i];
    hash *= 16777619;
  }
  return hash;
}

//传入一个c语言原始字符串，将其构造为ObjString并返回其指针
ObjString* takeString(char* chars, int length) {
  uint32_t hash = hashString(chars, length);
  ObjString* interned = tableFindString(&vm.strings, chars, length, hash); //若内存中只有一份副本，那么free传入的c字符串
  if (interned != NULL) {
    FREE_ARRAY(char, chars, length + 1);
    return interned;//返回找到的那份副本
  }
  return allocateString(chars, length, hash);
}

//传入用户源代码中的字符串，将其复制一份并存储下来——指存到哈希表
//返回其构造成的objstring指针
ObjString* copyString(const char* chars, int length) {
  uint32_t hash = hashString(chars, length);
  //若哈希表中已经含有该字符串，就不复制了
  ObjString* interned = tableFindString(&vm.strings, chars, length,  
                                        hash);
  if (interned != NULL) return interned;
  char* heapChars = ALLOCATE(char, length + 1); //在堆中分配空间来存储字符串常量
  memcpy(heapChars, chars, length);  //复制字符串
  heapChars[length] = '\0';
  
  //以上操作仅仅在堆中分配了一个原始的c字符串

  return allocateString(heapChars, length, hash);
}


ObjUpvalue* newUpvalue(Value* slot) {
  ObjUpvalue* upvalue = ALLOCATE_OBJ(ObjUpvalue, OBJ_UPVALUE);
  upvalue->closed = NIL_VAL;
  upvalue->location = slot;
  upvalue->next = NULL;
  return upvalue;
}

static void printFunction(ObjFunction* function) {
  if (function->name == NULL) {
    printf("<script>");
    return;
  }
  printf("<fn %s>", function->name->chars);
}

void printObject(Value value) {
  switch (OBJ_TYPE(value)) {
     case OBJ_BOUND_METHOD:
      printFunction(AS_BOUND_METHOD(value)->method->function);
      break;
    case OBJ_CLASS:
      printf("%s", AS_CLASS(value)->name->chars);
      break;
    case OBJ_CLOSURE:
      printFunction(AS_CLOSURE(value)->function);
      break;
    case OBJ_FUNCTION:
      printFunction(AS_FUNCTION(value));
      break;
    case OBJ_INSTANCE:
      printf("%s instance",
             AS_INSTANCE(value)->klass->name->chars);
      break;
    case OBJ_NATIVE:
      printf("<native fn>");
      break;
    case OBJ_STRING:
      printf("%s", AS_CSTRING(value));
      break;
    case OBJ_UPVALUE:
      printf("upvalue");
      break;
  }
}