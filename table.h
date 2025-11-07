#ifndef clox_table_h
#define clox_table_h

#include "common.h"
#include "value.h"

#define TABLE_MAX_LOAD 0.75


//hash table的entry结构体，键为执行objString的指针，值为标识符所对应的值
typedef struct {
  ObjString* key;
  Value value;
} Entry;
//NULL和NIl为空项；NULL和true是墓碑

/*
为什么要有墓碑：若删除一项后将对应位置设置为空项，则查找时都是查找到空项就停止，但该项下方可能还有顺延下来的项，所以
用墓碑来标识被删除的项

有关墓碑的增删改查策略：
# 关于查找
## 查找有没有某个键值：
获取到本应插入到的index，向后一个一个对比，跳过墓碑和非目标键值对，直到找到目标键值对或空项，键值对说明有，空项说明没有
## 若有该键值，则上边查找已经找到其位置
## 若没有该键值，查找该键值应该插到哪：
插到第一次找到的空项或墓碑中，才此情景中，在找到第一个墓碑后还要继续探测，直到检测到空项才能知道没有键



删除：
通过上述查找找到index后，将键值对换为墓碑

增加或修改：
获取到index后一个一个对比，
*/

//哈希表结构体
typedef struct {
  int count;
  int capacity;
  Entry* entries;
} Table;

void initTable(Table* table);
void freeTable(Table* table);
bool tableSet(Table* table, ObjString* key, Value value);
bool tableDelete(Table* table, ObjString* key);
void tableAddAll(Table* from, Table* to);
ObjString* tableFindString(Table* table, const char* chars, int length, uint32_t hash);
bool tableGet(Table* table, ObjString* key, Value* value);

void markTable(Table* table);
#endif