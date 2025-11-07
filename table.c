#include <stdlib.h>
#include <string.h>

#include "memory.h"
#include "object.h"
#include "table.h"
#include "value.h"

void initTable(Table* table) {
  table->count = 0;
  table->capacity = 0;
  table->entries = NULL;
}

void freeTable(Table* table) {
  FREE_ARRAY(Entry, table->entries, table->capacity);
  initTable(table);
}

//若当前哈希表中没有该**键值**：找到该键值在当前状态的哈希表中应该插入的地址
//若当前哈希表中有该**键值**：找到该键值在当前哈希表中的位置
static Entry* findEntry(Entry* entries, int capacity, ObjString* key) {
  /*
  uint32_t index = key->hash % capacity; 
  //取模运算是非常慢的（除法也是），可以用位运算达到相同的效果
  //因为初始容量是8，每次扩容乘2，所以用位运算可以达到相同的效果
  */
  uint32_t index = key->hash & (capacity - 1);
  Entry* tombstone = NULL;
  for (;;) {
    Entry* entry = &entries[index];
    if (entry->key == NULL) {
      if (IS_NIL(entry->value)) {
        // Empty entry.
        //遍历到了一个“空项”，那么当前哈希表中没有该键，返回第一次发现的墓碑或空项
        return tombstone != NULL ? tombstone : entry; //
      } else {
        // We found a tombstone.
        if (tombstone == NULL) tombstone = entry;
      }
    } else if (entry->key == key) {
      // We found the key.
      return entry;
    }

    //index = (index + 1) % capacity;不取模，用位运算代替
    index = (index + 1) & (capacity - 1);//线性探测
  }  
}

//查看表中是否有该键，有呢返回true，并把值存在value指向的内存中
bool tableGet(Table* table, ObjString* key, Value* value) {
  if (table->count == 0) return false;

  Entry* entry = findEntry(table->entries, table->capacity, key);
  if (entry->key == NULL) return false;

  *value = entry->value;
  return true;
}

static void adjustCapacity(Table* table, int capacity) {
  Entry* entries = ALLOCATE(Entry, capacity); //分配新表的空间
  for (int i = 0; i < capacity; i++) {
    entries[i].key = NULL;
    entries[i].value = NIL_VAL;
  }
  table->count = 0;
  for (int i = 0; i < table->capacity; i++) {
    Entry* entry = &table->entries[i];  //取出原表的每一个entry
    if (entry->key == NULL) continue; //墓碑或空项

    Entry* dest = findEntry(entries, capacity, entry->key);//找到其在新表中的位置
    dest->key = entry->key;
    dest->value = entry->value;
    table->count++;
  }

  FREE_ARRAY(Entry, table->entries, table->capacity);

  table->entries = entries;
  table->capacity = capacity;
}

//将一个键值对插入哈希表，或修改原本的键值对
bool tableSet(Table* table, ObjString* key, Value value) {
  if (table->count + 1 > table->capacity * TABLE_MAX_LOAD) {  //检查大小，以决定是否调整容量
    int capacity = GROW_CAPACITY(table->capacity);
    adjustCapacity(table, capacity);
  }
  Entry* entry = findEntry(table->entries, table->capacity, key);  //找到entry的地址
  
  bool isNewKey = entry->key == NULL;
  if (isNewKey && IS_NIL(entry->value)) table->count++; //当该项是空项时，增加计数
  //如果是替换了墓碑，则不增加计数

  //插入键值对
  entry->key = key;
  entry->value = value;
  return isNewKey;
}

bool tableDelete(Table* table, ObjString* key) {
  if (table->count == 0) return false;

  // Find the entry.
  Entry* entry = findEntry(table->entries, table->capacity, key);
  if (entry->key == NULL) return false;

  // Place a tombstone in the entry.  规定NULL和true的键值对为tombtone
  entry->key = NULL;
  entry->value = BOOL_VAL(true);

  return true;
}

void tableAddAll(Table* from, Table* to) {
  for (int i = 0; i < from->capacity; i++) {
    Entry* entry = &from->entries[i];
    if (entry->key != NULL) {
      tableSet(to, entry->key, entry->value);
    }
  }
}

//查找哈希表中是否有 与传入的c原始字符串相同的 字符串
ObjString* tableFindString(Table* table, const char* chars, int length, uint32_t hash) {
  if (table->count == 0) return NULL;

  //uint32_t index = hash % table->capacity;不取模，用位运算代替
  uint32_t index = hash & (table->capacity - 1);
  for (;;) {
    Entry* entry = &table->entries[index];
    if (entry->key == NULL) {
      // Stop if we find an empty non-tombstone entry.
      if (IS_NIL(entry->value)) return NULL;
    } else if (entry->key->length == length &&
        entry->key->hash == hash &&
        memcmp(entry->key->chars, chars, length) == 0) {
      //以上对比的顺序是有说法的，利用了和运算的短路性，如果前两个条件不满足，就不用检测第三个条件了，就不用
      //每个字符串都一个一个字符的比较了

      // We found it.
      return entry->key;
    }

    //index = (index + 1) % table->capacity;不取模，用位运算代替
    index = (index + 1) & (table->capacity - 1);
  }
}

//垃圾回收时，删除被标记的，存在于“VM的字符串字面量哈希表”中的字符串
void tableRemoveWhite(Table* table) {
  for (int i = 0; i < table->capacity; i++) {
    Entry* entry = &table->entries[i];
    if (entry->key != NULL && !entry->key->obj.isMarked) {
      tableDelete(table, entry->key);
    }
  }
}

void markTable(Table* table) {
  for (int i = 0; i < table->capacity; i++) { //遍历哈希表
    Entry* entry = &table->entries[i];
    markObject((Obj*)entry->key);        //标记键字符串（标识符）
    markValue(entry->value);       //标记值
  }
}