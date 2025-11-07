#include <stdlib.h>

#include "compiler.h"
#include "memory.h"
#include "vm.h"

#ifdef DEBUG_LOG_GC
#include <stdio.h>
#include "debug.h"
#endif

#define GC_HEAP_GROW_FACTOR 2

//为什么用wrap一个realloc来执行内存分配和free？当涉及GC时，
void* reallocate(void* pointer, size_t oldSize, size_t newSize) {
  vm.bytesAllocated += newSize - oldSize; //更新分配的内存总量

  if (newSize > oldSize) {  //在分配内存的时候才会尽可能频繁的垃圾回收，而不是在释放内存的时候
    #ifdef DEBUG_STRESS_GC
    collectGarbage();
    #endif
  }

  if (vm.bytesAllocated > vm.nextGC) {  //判断是否进行垃圾回收
      collectGarbage();
  }
  
  if (newSize == 0) {
    free(pointer);
    return NULL;
  }

  void* result = realloc(pointer, newSize);
  if (result == NULL) exit(1);
  return result;
}

static void freeObject(Obj* object) {
  //垃圾回收日志
#ifdef DEBUG_LOG_GC
  printf("%p free type %d\n", (void*)object, object->type);
#endif

  switch (object->type) {
    case OBJ_BOUND_METHOD:
      FREE(ObjBoundMethod, object);   //不拥有自己的字段
      break;
    case OBJ_CLASS: {
      ObjClass* klass = (ObjClass*)object;
      freeTable(&klass->methods);
      FREE(ObjClass, object);
      break;
    } 
    case OBJ_CLOSURE: {
      ObjClosure* closure = (ObjClosure*)object;
      FREE_ARRAY(ObjUpvalue*, closure->upvalues,
                 closure->upvalueCount);
      FREE(ObjClosure, object);   //只free了objclosure，并没有free objfunction
      break;
    }
    case OBJ_FUNCTION: {
      ObjFunction* function = (ObjFunction*)object;
      freeChunk(&function->chunk);
      FREE(ObjFunction, object);
      break;
    }
    case OBJ_INSTANCE: {
      ObjInstance* instance = (ObjInstance*)object;
      freeTable(&instance->fields);
      FREE(ObjInstance, object);
      break;
    }
    case OBJ_NATIVE:
      FREE(ObjNative, object);
      break;
    case OBJ_STRING: {
      ObjString* string = (ObjString*)object;
      FREE_ARRAY(char, string->chars, string->length + 1);
      FREE(ObjString, object);
      break;
    }
    case OBJ_UPVALUE:
      FREE(ObjUpvalue, object);
      break;
  }
}

void freeObjects() {
  Obj* object = vm.objects;
  while (object != NULL) {
    Obj* next = object->next;
    freeObject(object);
    object = next;
  }
  free(vm.grayStack); 
}

void markObject(Obj* object) {
  if (object == NULL) return;   
  if (object->isMarked) return;   //若被标记，直接返回，防止指针之间循环指向
  
#ifdef DEBUG_LOG_GC          //打印被marked的obj的地址还有值
  printf("%p mark ", (void*)object);
  printValue(OBJ_VAL(object));
  printf("\n");
#endif
  object->isMarked = true;

  if (vm.grayCapacity < vm.grayCount + 1) {   //是否需要扩张灰色栈
    vm.grayCapacity = GROW_CAPACITY(vm.grayCapacity);
    vm.grayStack = (Obj**)realloc(vm.grayStack,
                                  sizeof(Obj*) * vm.grayCapacity);
  }

  if (vm.grayStack == NULL) exit(1);

  vm.grayStack[vm.grayCount++] = object; //将该obj加入灰色栈，即工作列表
}

//对于number bool null来说他们直接占用Value本身的字段，所以垃圾回收不涉及他们
void markValue(Value value) {
  if (IS_OBJ(value)) markObject(AS_OBJ(value));
}

static void markArray(ValueArray* array) {
  for (int i = 0; i < array->count; i++) {
    markValue(array->values[i]);
  }
}

static void blackenObject(Obj* object) {

#ifdef DEBUG_LOG_GC
  printf("%p blacken ", (void*)object);
  printValue(OBJ_VAL(object));
  printf("\n");
#endif

  switch (object->type) {
    case OBJ_BOUND_METHOD: {
      ObjBoundMethod* bound = (ObjBoundMethod*)object;
      markValue(bound->receiver);
      markObject((Obj*)bound->method);
      break;
    }
    case OBJ_CLASS: {
      ObjClass* klass = (ObjClass*)object;
      markObject((Obj*)klass->name);
      markTable(&klass->methods);
      break;
    }
    case OBJ_CLOSURE: {
      ObjClosure* closure = (ObjClosure*)object;
      markObject((Obj*)closure->function);    //标记函数
      for (int i = 0; i < closure->upvalueCount; i++) {
        markObject((Obj*)closure->upvalues[i]);  //标记上值数组
      }
      break;
    }
    case OBJ_FUNCTION: {
      ObjFunction* function = (ObjFunction*)object;
      markObject((Obj*)function->name);             //函数名字符串，存储在字符串哈希表中
      markArray(&function->chunk.constants);        //字节码的常量表
      break;
    }
    case OBJ_INSTANCE: {
      ObjInstance* instance = (ObjInstance*)object;
      markObject((Obj*)instance->klass);
      markTable(&instance->fields);
      break;
    }
    case OBJ_UPVALUE:
      markValue(((ObjUpvalue*)object)->closed); //开放上值的closed是null
      break;
    case OBJ_NATIVE:
    case OBJ_STRING:   //不用处理该中对象中的chars字段，它不是对象，在其他对象的处理中，会把objString当作整体处理
      break;
  }
}

static void markRoots() {
  for (Value* slot = vm.stack; slot < vm.stackTop; slot++) {   //遍历虚拟机的运行时栈，标记栈上的root
    markValue(*slot);
  }
  for (int i = 0; i < vm.frameCount; i++) {  //遍历虚拟机的函数调用栈上的闭包对象
    markObject((Obj*)vm.frames[i].closure);
  }
  for (ObjUpvalue* upvalue = vm.openUpvalues;
       upvalue != NULL;
       upvalue = upvalue->next) {  //遍历开放上值链表，标记开放上值对象
    markObject((Obj*)upvalue);
  }
  markTable(&vm.globals); //标记哈希表中的全局变量
  markCompilerRoots();    //标记编译期的root
  markObject((Obj*)vm.initString);
}

//处理灰色栈（即工作列表）
static void traceReferences() {
  while (vm.grayCount > 0) {
    Obj* object = vm.grayStack[--vm.grayCount];
    blackenObject(object);
  }
}

static void sweep() {
  Obj* previous = NULL;
  Obj* object = vm.objects;
  while (object != NULL) {   //遍历链表
    if (object->isMarked) {  //被标记，无需释放内存
      object->isMarked = false; //取消标记，以进行下一次垃圾回收
      previous = object;
      object = object->next;
    } else {                 //未被标记，需要释放内存
      Obj* unreached = object;
      object = object->next;
      if (previous != NULL) {  //不是首节点
        previous->next = object;
      } else {                 //是首节点，重新设置首节点
        vm.objects = object;
      }

      freeObject(unreached);
    }
  }
}

void collectGarbage() {
#ifdef DEBUG_LOG_GC
  printf("-- gc begin\n");  //开始垃圾回收
  size_t before = vm.bytesAllocated;
#endif

  markRoots();
  traceReferences();
  tableRemoveWhite(&vm.strings);  //先清除 “VM的字面量字符串哈希表” 中要被free的字符串
  sweep();
  vm.nextGC = vm.bytesAllocated * GC_HEAP_GROW_FACTOR; //更新该变量
#ifdef DEBUG_LOG_GC
  printf("-- gc end\n");  //结束垃圾回收
  printf("   collected %zu bytes (from %zu to %zu) next at %zu\n",
         before - vm.bytesAllocated, before, vm.bytesAllocated,
         vm.nextGC);
#endif
}