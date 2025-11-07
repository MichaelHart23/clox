#ifndef clox_vm_h
#define clox_vm_h

#include "object.h"
#include "chunk.h"
#include "value.h"
#include "table.h"

#define FRAMES_MAX 64
#define STACK_MAX (FRAMES_MAX * UINT8_COUNT)

typedef struct {
  ObjClosure* closure;   //函数调用栈帧对应的函数
  uint8_t* ip;           //指向要执行的字节码
  Value* slots;          //函数栈帧的在栈中的起始地址
} CallFrame;

typedef struct {
  CallFrame frames[FRAMES_MAX]; //函数调用栈
  int frameCount;              //当前函数的栈帧高度
  Value stack[STACK_MAX];  
  Value* stackTop;        
  Table globals;          //全局变量标识符字符串的哈希表

  Table strings;          //字符串常量的哈希表。intern string，如果有两个相同的字符串常量，那么他们在内存中只有一份副本
  //该哈希表的键位objString*，值为空，之所以用哈希表是因为方便查找
  //在编译期，遇到一个字符串字面量之后，就将其加入该哈希表了

  ObjString* initString; //类对象的初始化函数统一都叫这个名字，若是能在method哈希表中找到改名字对应的函数，则有初始化函数

  ObjUpvalue* openUpvalues; //指向开放上值的链表的头指针，该链表是有序的，链表的顺序即是开放上值从栈顶到栈底的顺序
  
  size_t bytesAllocated;    //虚拟机分配的内存总数
  size_t nextGC;            //触发下一次垃圾回收的阈值
  Obj* objects;           //垃圾回收用，指向链表的头节点，链表串联起所有创建的对象
  int grayCount;
  int grayCapacity;
  Obj** grayStack;        //灰色栈
} VM;

typedef enum {
  INTERPRET_OK,
  INTERPRET_COMPILE_ERROR,
  INTERPRET_RUNTIME_ERROR
} InterpretResult;

extern VM vm;

void initVM();
void freeVM();
InterpretResult interpret(const char* source);
void push(Value value);
Value pop();

#endif