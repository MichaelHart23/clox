#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "common.h"
#include "compiler.h"
#include "memory.h"
#include "scanner.h"

#ifdef DEBUG_PRINT_CODE
#include "debug.h"
#endif

typedef struct {
  Token current;
  Token previous;
  bool hadError;
  bool panicMode;
} Parser;

typedef enum {
  PREC_NONE,
  PREC_ASSIGNMENT,  // =
  PREC_OR,          // or
  PREC_AND,         // and
  PREC_EQUALITY,    // == !=
  PREC_COMPARISON,  // < > <= >=
  PREC_TERM,        // + -
  PREC_FACTOR,      // * /
  PREC_UNARY,       // ! -
  PREC_CALL,        // . ()
  PREC_PRIMARY
} Precedence; //值越大，优先级越高

typedef void (*ParseFn)(bool canAssign);

typedef struct {
  ParseFn prefix;        //token作为前缀的处理函数，比如!和-; 或者token自身的处理函数，比如number
  ParseFn infix;         //token作为中缀的处理函数
  Precedence precedence;
} ParseRule;

typedef struct {
  Token name;
  int depth;
  bool isCaptured; //该局部变量是否被捕获为上值
} Local;

typedef struct {
  uint8_t index;    //要么是上值所对应的局部变量在局部变量数组中的索引(局部变量数组上一层作用域的), 要么是在上一层函数的上值数组中的索引
  bool isLocal;     //true代表上值是上层函数的局部变量，false表示上值是上层函数的更外层函数的局部变量
} Upvalue;

typedef enum {
  TYPE_FUNCTION, //普通函数
  TYPE_INITIALIZER,//初始化函数
  TYPE_METHOD,   //方法
  TYPE_SCRIPT    //脚本：隐式函数，所有的字节码都属于该函数
} FunctionType;


//每一个函数都有一个compiler
typedef struct Compiler {
  struct Compiler* enclosing;  //以链表的形式构造一个编译器栈，用于在切换编译器后切换回来
  ObjFunction* function;   //可以是顶层隐式主函数，所有的不在定义的函数体内部的代码都默认属于这个函数
  FunctionType type;
  Local locals[UINT8_COUNT];
  int localCount;
  Upvalue upvalues[UINT8_COUNT];  //编译时upvalue数组，上值在该数组中的排序与运行时的上值数组时一样的
  int scopeDepth;  //当前作用域的深度
} Compiler;


//如果在一个method中定义一个class，则该结构体之间会形成一个链表
typedef struct ClassCompiler {
  struct ClassCompiler* enclosing;
  bool hasSuperclass;
} ClassCompiler;

Parser parser;
Compiler* current = NULL;   //表示现在正在编译哪个函数的代码

ClassCompiler* currentClass = NULL;  //该变量表示当前正在编译的，最内层的类


//因为user定义的函数和顶层隐式main函数所对应的字节码（chunk）是分开的，所以有了该函数
static Chunk* currentChunk() {
  return &current->function->chunk;
}

static void emitReturn();
static void emitConstant(Value value);

static void initCompiler(Compiler* compiler, FunctionType type) {
  compiler->enclosing = current;

  compiler->function = NULL;
  compiler->type = type;

  compiler->localCount = 0;
  compiler->scopeDepth = 0;

  compiler->function = newFunction();

  current = compiler; //初始化全局变量current

  //对于非隐式主函数，函数名早在funDeclaration中就存入哈希表了，所以这里的copyString没有进行复制操作
  if (type != TYPE_SCRIPT) {
    current->function->name = copyString(parser.previous.start, parser.previous.length);
  }

  //普通函数调用时：将locals数组的index为0的元素设置为空，在运行时，一个函数的callFrame的0号slot存的是函数本身
  //当调用method时该位置存的是对应的instance，之后在instance中就可以把this当作一个局部变量访问
  Local* local = &current->locals[current->localCount++];
  local->depth = 0;
  local->isCaptured = false;
  if (type != TYPE_FUNCTION) {   //对于method调用，把数组中0号局部变量的变量名设置为this
    local->name.start = "this";
    local->name.length = 4;
  } else {
    local->name.start = "";
    local->name.length = 0;
  }
}

static void expression();
static ParseRule* getRule(TokenType type);
static void parsePrecedence(Precedence precedence);

static void statement();
static void declaration();

static void errorAt(Token* token, const char* message) {
  if (parser.panicMode) return;
  parser.panicMode = true;
  fprintf(stderr, "[line %d] Error", token->line);

  if (token->type == TOKEN_EOF) {
    fprintf(stderr, " at end");
  } else if (token->type == TOKEN_ERROR) {
    // Nothing.
  } else {
    fprintf(stderr, " at '%.*s'", token->length, token->start);
  }

  fprintf(stderr, ": %s\n", message);
  parser.hadError = true;
}

static void errorAtCurrent(const char* message) {
  errorAt(&parser.current, message);
}

static void advance() {
  parser.previous = parser.current;

  for (;;) {
    parser.current = scanToken();
    if (parser.current.type != TOKEN_ERROR) break;

    errorAtCurrent(parser.current.start);
  }
}

static void consume(TokenType type, const char* message) {
  if (parser.current.type == type) {
    advance();
    return;
  }

  errorAtCurrent(message);
}


static bool check(TokenType type) {
  return parser.current.type == type;
}

//检查当前未被consume的token是是否为传入的类型，若是，则consume它返回true，若不是，不consume返回false
static bool match(TokenType type) {
  if (!check(type)) return false;
  advance();
  return true;
}



static void emitByte(uint8_t byte) {
  writeChunk(currentChunk(), byte, parser.previous.line);
}

static void emitBytes(uint8_t byte1, uint8_t byte2) {
  emitByte(byte1);
  emitByte(byte2);
}

static void emitLoop(int loopStart) {
  emitByte(OP_LOOP);

  //+2是考虑到OP_LOOP的两字节操作数所占的空间
  int offset = currentChunk()->count - loopStart + 2;
  if (offset > UINT16_MAX) error("Loop body too large.");

  emitByte((offset >> 8) & 0xff);
  emitByte(offset & 0xff);
}

static int emitJump(uint8_t instruction) {
  emitByte(instruction);
  emitByte(0xff);
  emitByte(0xff);
  return currentChunk()->count - 2;
}

//在user代码中碰到 单单一个“return;” 会调用该函数生成字节码，
//在函数结束时编译器自动调用该函数生成字节码防止函数没有写return导致函数不返回
static void emitReturn() {
  if (current->type == TYPE_INITIALIZER) {   //若是initializer，则返回对象本身
    emitBytes(OP_GET_LOCAL, 0);
  } else {                   //若是普通函数，添加作用是返回空值的字节码
    emitByte(OP_NIL);
  }
  emitByte(OP_RETURN);
}

//向常量数组中写入value，返回其八位的索引
static uint8_t makeConstant(Value value) {
  int constant = addConstant(currentChunk(), value);
  if (constant > UINT8_MAX) {
    error("Too many constants in one chunk.");
    return 0;
  }

  return (uint8_t)constant;
}

static void emitConstant(Value value) {
  emitBytes(OP_CONSTANT, makeConstant(value));
}

//offset实际上是jump指令的index，该函数的作用是使得jump指令能跳转到当前字节码
static void patchJump(int offset) {
  // -2 to adjust for the bytecode for the jump offset itself.
  int jump = currentChunk()->count - offset - 2;

  if (jump > UINT16_MAX) {
    error("Too much code to jump over.");
  }

  currentChunk()->code[offset] = (jump >> 8) & 0xff;
  currentChunk()->code[offset + 1] = jump & 0xff;
}

static ObjFunction* endCompiler() {
  emitReturn();//在函数的字节码最末尾添加作用是返回空值的字节码，该字节码不一定会被执行
  //因为函数中可能还有其他的return语句，该字节码的作用为防止用户没写return语句导致函数不会返回

  ObjFunction* function = current->function;
  #ifdef DEBUG_PRINT_CODE
  if (!parser.hadError) {
    disassembleChunk(currentChunk(), function->name != NULL
        ? function->name->chars : "<script>");
  }
  #endif
  current = current->enclosing;
  return function;
}




static void beginScope() {
  current->scopeDepth++;
}

//虽然函数结束不会调用endscope，但函数不仅可能定义在函数中，也有可能定义在单单两个大括号中，这就是这段代码发挥作用的地方
//对于函数的结束，在return字节码中指向相应的功能
static void endScope() {
  current->scopeDepth--;

  //当一个局部作用域结束后，清理其局部变量
  while (current->localCount > 0 &&
         current->locals[current->localCount - 1].depth >
            current->scopeDepth) {
    if (current->locals[current->localCount - 1].isCaptured) {
      emitByte(OP_CLOSE_UPVALUE); //该局部变量为上值，将其转存到堆上
    } else {
      emitByte(OP_POP);
    }
    current->localCount--;
  }
}




static void binary(bool canAssign) {
  TokenType operatorType = parser.previous.type;
  ParseRule* rule = getRule(operatorType);
  parsePrecedence((Precedence)(rule->precedence + 1)); //这里加一是为了实现相同操作符的左结合性，与parseprecedence中的小于等于的条件判断配合

  switch (operatorType) {
    case TOKEN_BANG_EQUAL:    emitBytes(OP_EQUAL, OP_NOT); break;
    case TOKEN_EQUAL_EQUAL:   emitByte(OP_EQUAL); break;
    case TOKEN_GREATER:       emitByte(OP_GREATER); break;
    case TOKEN_GREATER_EQUAL: emitBytes(OP_LESS, OP_NOT); break;
    case TOKEN_LESS:          emitByte(OP_LESS); break;
    case TOKEN_LESS_EQUAL:    emitBytes(OP_GREATER, OP_NOT); break;
    case TOKEN_PLUS:          emitByte(OP_ADD); break;
    case TOKEN_MINUS:         emitByte(OP_SUBTRACT); break;
    case TOKEN_STAR:          emitByte(OP_MULTIPLY); break;
    case TOKEN_SLASH:         emitByte(OP_DIVIDE); break;
    default: return; // Unreachable.
  }
}

static void call(bool canAssign) {
  uint8_t argCount = argumentList();  //在栈上留下所有的的参数。返回参数个数
  emitBytes(OP_CALL, argCount);       //参数个数作为函数调用的操作数
}

static void dot(bool canAssign) {
  consume(TOKEN_IDENTIFIER, "Expect property name after '.'.");
  uint8_t name = identifierConstant(&parser.previous);

  if (canAssign && match(TOKEN_EQUAL)) {
    expression();
    emitBytes(OP_SET_PROPERTY, name);
  } else if (match(TOKEN_LEFT_PAREN)) {  //当user直接调用方法，而不是把方法作为一个property获取时
    uint8_t argCount = argumentList();
    emitBytes(OP_INVOKE, name); 
    emitByte(argCount); //invoke后跟两个参数，一个是method名，一个是参数个数
  } else {
    emitBytes(OP_GET_PROPERTY, name);
  }
}

static void literal(bool canAssign) {
  switch (parser.previous.type) {
    case TOKEN_FALSE: emitByte(OP_FALSE); break;
    case TOKEN_NIL: emitByte(OP_NIL); break;
    case TOKEN_TRUE: emitByte(OP_TRUE); break;
    default: return; // Unreachable.
  }
}

static void grouping(bool canAssign) {
  expression();
  consume(TOKEN_RIGHT_PAREN, "Expect ')' after expression.");
}

static void number(bool canAssign) {
  double value = strtod(parser.previous.start, NULL);
  emitConstant(NUMBER_VAL(value));
}

static void string(bool canAssign) {
  //copyString返回的是指向 构建的objstring的指针，再用OBJ_VAL构建出Value，作为Value传参
  emitConstant(OBJ_VAL(copyString(parser.previous.start + 1, parser.previous.length - 2)));
}


static void namedVariable(Token name, bool canAssign) {
  uint8_t getOp, setOp;
  int arg = resolveLocal(current, &name);
  if (arg != -1) {
    getOp = OP_GET_LOCAL;  //为什么局部变量在 局部变量数组 中的索引就是其在栈中的位置？语句无痕于栈
    setOp = OP_SET_LOCAL;
  } else if ((arg = resolveUpvalue(current, &name)) != -1) { //若此处arg不是-1，则为上值在上值数组中的索引
    getOp = OP_GET_UPVALUE;
    setOp = OP_SET_UPVALUE;
  } else {
    arg = identifierConstant(&name);
    getOp = OP_GET_GLOBAL;
    setOp = OP_SET_GLOBAL;
  }
  if (canAssign && match(TOKEN_EQUAL)) {
    //给变量赋值，先编译右边的expression，再将赋值指令的字节码，等执行时值就直接在栈中的了
    expression();
    emitBytes(setOp, (uint8_t)arg);
  } else {
    //取变量的值
    emitBytes(getOp, (uint8_t)arg);
  }
}

static void variable(bool canAssign) {
  namedVariable(parser.previous, canAssign);
}


static Token syntheticToken(const char* text) {
  Token token;
  token.start = text;
  token.length = (int)strlen(text);
  return token;
}

static void super_(bool canAssign) {
  if (currentClass == NULL) {
    error("Can't use 'super' outside of a class.");
  } else if (!currentClass->hasSuperclass) {
    error("Can't use 'super' in a class with no superclass.");
  }
  consume(TOKEN_DOT, "Expect '.' after 'super'.");
  consume(TOKEN_IDENTIFIER, "Expect superclass method name.");
  uint8_t name = identifierConstant(&parser.previous);
  namedVariable(syntheticToken("this"), false); //放出字节码OP_GET.. ,将子类instance放到栈顶 
  if (match(TOKEN_LEFT_PAREN)) {  //直接调用，在这种情况下，callFrame的0号slot就是上一行代码中放到栈上的instance
    uint8_t argCount = argumentList();
    namedVariable(syntheticToken("super"), false); //放出字节码OP_GET.. ,将父类objClass放到栈顶 
    emitBytes(OP_SUPER_INVOKE, name);
    emitByte(argCount);
  } else { //作为值存起来之后调用
    namedVariable(syntheticToken("super"), false); //放出字节码OP_GET.. ,将父类objClass放到栈顶 
    emitBytes(OP_GET_SUPER, name);
  }
}

static void this_(bool canAssign) {
  if (currentClass == NULL) { //若当前的不在任何类内（method内）访问this，则报错
    error("Can't use 'this' outside of a class.");
    return;
  }
  variable(false);  //把this当作一个局部变量访问，此时parser.previous正是this
} 

static void unary(bool canAssign) {
  TokenType operatorType = parser.previous.type;

  // Compile the operand.
   parsePrecedence(PREC_UNARY);

  // Emit the operator instruction.
  switch (operatorType) {
    case TOKEN_BANG: emitByte(OP_NOT); break;
    case TOKEN_MINUS: emitByte(OP_NEGATE); break;
    default: return; // Unreachable.
  }
}

static void and_(bool canAssign) {
  int endJump = emitJump(OP_JUMP_IF_FALSE); //短路的实现方式，and_左边的表达式已经计算完成，待在栈顶，若该值为假直接跳过剩余的表达式解析

  emitByte(OP_POP);  //若and_左边的表达式为真，继续执行，pop出表达式的值
  parsePrecedence(PREC_AND);

  patchJump(endJump);
}

static void or_(bool canAssign) {
  int elseJump = emitJump(OP_JUMP_IF_FALSE);
  int endJump = emitJump(OP_JUMP);

  patchJump(elseJump); //若or左边的条件为假，就跳到这里，继续解析右边的条件
  emitByte(OP_POP);

  parsePrecedence(PREC_OR);
  patchJump(endJump); //若为真，就跳过解析右边的条件，跳到这里
}

ParseRule rules[] = {
  [TOKEN_LEFT_PAREN]    = {grouping, call,   PREC_CALL}, //左括号可以看作函数调用的中缀
  [TOKEN_RIGHT_PAREN]   = {NULL,     NULL,   PREC_NONE},
  [TOKEN_LEFT_BRACE]    = {NULL,     NULL,   PREC_NONE}, 
  [TOKEN_RIGHT_BRACE]   = {NULL,     NULL,   PREC_NONE},
  [TOKEN_COMMA]         = {NULL,     NULL,   PREC_NONE},
  [TOKEN_DOT]           = {NULL,     dot,    PREC_CALL},
  [TOKEN_MINUS]         = {unary,    binary, PREC_TERM},
  [TOKEN_PLUS]          = {NULL,     binary, PREC_TERM},
  [TOKEN_SEMICOLON]     = {NULL,     NULL,   PREC_NONE},
  [TOKEN_SLASH]         = {NULL,     binary, PREC_FACTOR},
  [TOKEN_STAR]          = {NULL,     binary, PREC_FACTOR},
  [TOKEN_BANG]          = {unary,    NULL,   PREC_NONE},
  [TOKEN_BANG_EQUAL]    = {NULL,     binary, PREC_EQUALITY},
  [TOKEN_EQUAL_EQUAL]   = {NULL,     binary, PREC_EQUALITY},
  [TOKEN_GREATER]       = {NULL,     binary, PREC_COMPARISON},
  [TOKEN_GREATER_EQUAL] = {NULL,     binary, PREC_COMPARISON},
  [TOKEN_LESS]          = {NULL,     binary, PREC_COMPARISON},
  [TOKEN_LESS_EQUAL]    = {NULL,     binary, PREC_COMPARISON},
  [TOKEN_IDENTIFIER]    = {variable, NULL,   PREC_NONE},
  [TOKEN_STRING]        = {string,   NULL,   PREC_NONE},
  [TOKEN_NUMBER]        = {number,   NULL,   PREC_NONE},
  [TOKEN_AND]           = {NULL,     and_,   PREC_AND},
  [TOKEN_CLASS]         = {NULL,     NULL,   PREC_NONE},
  [TOKEN_ELSE]          = {NULL,     NULL,   PREC_NONE},
  [TOKEN_FALSE]         = {literal,  NULL,   PREC_NONE},
  [TOKEN_FOR]           = {NULL,     NULL,   PREC_NONE},
  [TOKEN_FUN]           = {NULL,     NULL,   PREC_NONE},
  [TOKEN_IF]            = {NULL,     NULL,   PREC_NONE},
  [TOKEN_NIL]           = {literal,  NULL,   PREC_NONE},
  [TOKEN_OR]            = {NULL,     or_,    PREC_OR},
  [TOKEN_PRINT]         = {NULL,     NULL,   PREC_NONE},
  [TOKEN_RETURN]        = {NULL,     NULL,   PREC_NONE},
  [TOKEN_SUPER]         = {super_,   NULL,   PREC_NONE},
  [TOKEN_THIS]          = {this_,    NULL,   PREC_NONE},
  [TOKEN_TRUE]          = {literal,  NULL,   PREC_NONE},
  [TOKEN_VAR]           = {NULL,     NULL,   PREC_NONE},
  [TOKEN_WHILE]         = {NULL,     NULL,   PREC_NONE},
  [TOKEN_ERROR]         = {NULL,     NULL,   PREC_NONE},
  [TOKEN_EOF]           = {NULL,     NULL,   PREC_NONE},
};

//该函数生成的字节码（无论一元或二元表达式）采用逆波兰表示法（后缀表示法）来表示表达式的方法，搭配栈来计算表达式
static void parsePrecedence(Precedence precedence) {
  advance();
  ParseFn prefixRule = getRule(parser.previous.type)->prefix;
  if (prefixRule == NULL) {
    error("Expect expression.");
    return;
  }

  //解决类似 a * b = c + d; 这样的表达式，这样设计等解析到b时，*的优先级大于=，就会先处理a*b，而不是正确的处理赋值
  //也就是说会按照(a*b)=(c+d)处理，而不是以a*(b=c+d)处理
  bool canAssign = precedence <= PREC_ASSIGNMENT;
  prefixRule(canAssign);

  //该传入的表达式precedence是上一个操作符的优先级，该循环比较上一个操作符与当前操作符的优先级
  //由于刚开始传入的是第二低的ASSIGNMENT，所以该函数的第一层调用会一直循环下去，直到碰到优先级为NONE的token
  while (precedence <= getRule(parser.current.type)->precedence) {
    advance();
    ParseFn infixRule = getRule(parser.previous.type)->infix;
    infixRule(canAssign);
  }
  //上方错误写法的表达式的报错
  if (canAssign && match(TOKEN_EQUAL)) {
    error("Invalid assignment target.");
  }
}




//构造标识符的字符串，将字符串作为OBJ_VAL加入常量数组中，返回索引
static uint8_t identifierConstant(Token* name) {
  return makeConstant(OBJ_VAL(copyString(name->start,
                                         name->length)));
}

static bool identifiersEqual(Token* a, Token* b) {
  if (a->length != b->length) return false;
  return memcmp(a->start, b->start, a->length) == 0;
}

static int resolveLocal(Compiler* compiler, Token* name) {
  for (int i = compiler->localCount - 1; i >= 0; i--) {
    Local* local = &compiler->locals[i];
    if (identifiersEqual(name, &local->name)) {
      if (local->depth == -1) {
        error("Can't read local variable in its own initializer.");
      }
      return i;
    }
  }

  return -1;
}

static int addUpvalue(Compiler* compiler, uint8_t index, bool isLocal) {
  int upvalueCount = compiler->function->upvalueCount;
  for (int i = 0; i < upvalueCount; i++) { //当函数多次访问同一个upvalue时，只存储一个版本
    Upvalue* upvalue = &compiler->upvalues[i];
    if (upvalue->index == index && upvalue->isLocal == isLocal) {
      return i;
    }
  }
  if (upvalueCount == UINT8_COUNT) {
    error("Too many closure variables in function.");
    return 0;
  }
  compiler->upvalues[upvalueCount].isLocal = isLocal;
  compiler->upvalues[upvalueCount].index = index;
  return compiler->function->upvalueCount++;
}

static int resolveUpvalue(Compiler* compiler, Token* name) {
  if (compiler->enclosing == NULL) return -1;

  int local = resolveLocal(compiler->enclosing, name);  //从上一层作用域中找这个变量，递归一定终止在这里
  if (local != -1) {
    compiler->enclosing->locals[local].isCaptured = true;//标记局部变量被捕获为上值
    return addUpvalue(compiler, (uint8_t)local, true);  //true，捕获的是上一层函数的局部变量，传入的index对应的在上一层函数局部变量数组中的索引
  }
  
  /*该递归实现了“从该函数的所有外层函数中寻找上值”。并且当某个外层函数没有访问某变量时，该外层函数也会将该变量
    作为上值。

  */
  int upvalue = resolveUpvalue(compiler->enclosing, name); 
  if (upvalue != -1) {
    return addUpvalue(compiler, (uint8_t)upvalue, false); //false，捕获的是上一层函数的上值，传入的index对应的是在上一层函数的上值数组中的索引
  }

  return -1;
}

//加入局部变量的数组中，
static void addLocal(Token name) {
  if (current->localCount == UINT8_COUNT) {
    error("Too many local variables in function.");
    return;
  }
  Local* local = &current->locals[current->localCount++];
  local->name = name;
  local->depth = -1;
  local->isCaptured = false;
}

//仅处理局部变量：将局部变量加入数组
static void declareVariable() {
  if (current->scopeDepth == 0) return;  //不处理全局变量
  Token* name = &parser.previous;        //即标识符
  //防止同一作用域下的同名变量声明
  for (int i = current->localCount - 1; i >= 0; i--) { //从尾到头检查
    Local* local = &current->locals[i];
    if (local->depth != -1 && local->depth < current->scopeDepth) { //直到超出当前作用域
      break; 
    }

    if (identifiersEqual(name, &local->name)) {
      error("Already a variable with this name in this scope.");
    }
  }
  addLocal(*name);
}

//对全局变量：消耗标识符token，将标识符字符串加入常量表中，返回其再常量表中的索引，用于之后定义全局变量
//对局部变量：消耗标识符token，加入局部变量数组中
static uint8_t parseVariable(const char* errorMessage) {
  consume(TOKEN_IDENTIFIER, errorMessage);
  declareVariable(); //仅处理局部变量的函数

  //没有将局部变量的名字加入到常量表中，仅处理全局变量
  if (current->scopeDepth > 0) return 0;
  return identifierConstant(&parser.previous);
}

//标记locals数组中最新的local变量为已初始化
static void markInitialized() {
  if (current->scopeDepth == 0) return; //不处理全局变量
  current->locals[current->localCount - 1].depth =
      current->scopeDepth;
}

//对于全局变量向字节码数组中加入“OP_DEFINE_GLOBAL”，以及标识符在常量表中的索引
//对于局部变量，标记为已初始化
static void defineVariable(uint8_t global) {
  //没有为局部变量生成字节码，仅在local数组内标记为已初始化
  if (current->scopeDepth > 0) { 
    markInitialized();
    return;
  }
  emitBytes(OP_DEFINE_GLOBAL, global);
}

static uint8_t argumentList() {
  uint8_t argCount = 0;
  if (!check(TOKEN_RIGHT_PAREN)) {
    do {
      expression();
      if (argCount == 255) {
        error("Can't have more than 255 arguments.");
      }
      argCount++;
    } while (match(TOKEN_COMMA));
  }
  consume(TOKEN_RIGHT_PAREN, "Expect ')' after arguments.");
  return argCount;
}



static ParseRule* getRule(TokenType type) {
  return &rules[type];
}

static void expression() {
  parsePrecedence(PREC_ASSIGNMENT);
}

static void block() {
  while (!check(TOKEN_RIGHT_BRACE) && !check(TOKEN_EOF)) {
    declaration();
  }

  consume(TOKEN_RIGHT_BRACE, "Expect '}' after block.");
}

static void function(FunctionType type) {
  Compiler compiler;
  initCompiler(&compiler, type);
  beginScope();  //局部作用域已经开始，包括参数。 同时该局部作用域不会结束，因为该函数的独有自己的chunk，这个chunk中所有的代码都属于该局部作用域

  consume(TOKEN_LEFT_PAREN, "Expect '(' after function name.");
  if (!check(TOKEN_RIGHT_PAREN)) {      //处理参数
    do {
      current->function->arity++;
      if (current->function->arity > 255) {
        errorAtCurrent("Can't have more than 255 parameters.");
      }
      uint8_t constant = parseVariable("Expect parameter name.");
      defineVariable(constant);
    } while (match(TOKEN_COMMA));
  }
  consume(TOKEN_RIGHT_PAREN, "Expect ')' after parameters.");
  consume(TOKEN_LEFT_BRACE, "Expect '{' before function body.");
  block();

  ObjFunction* function = endCompiler();  //退出刚刚定义的函数的作用域，返回上一级作用域

  //一旦出现OP_CLOSURE，说明在当前作用域中定义了一个函数，而当前作用域本身就有可能是函数
  emitBytes(OP_CLOSURE, makeConstant(OBJ_VAL(function))); //在函数定义的上一层的抛出的字节码
  //之后和caller中的defineVariable联动，定义 (全局变量)? 函数名

  for (int i = 0; i < function->upvalueCount; i++) { //此处的变量compiler就是对应刚刚定义的函数
    emitByte(compiler.upvalues[i].isLocal ? 1 : 0);
    emitByte(compiler.upvalues[i].index);
  }
}

//若函数是定义在全局，则把函数名当作全局变量来处理
//若函数定义在局部，则把函数名当作局部变量来处理
static void funDeclaration() {
  uint8_t global = parseVariable("Expect function name.");
  markInitialized();       //标记定义在局部的函数为已初始化，以实现递归
  function(TYPE_FUNCTION);
  defineVariable(global);
}

static void method() {
  consume(TOKEN_IDENTIFIER, "Expect method name.");
  uint8_t constant = identifierConstant(&parser.previous);
  FunctionType type = TYPE_METHOD;
  if (parser.previous.length == 4 &&
      memcmp(parser.previous.start, "init", 4) == 0) {
    type = TYPE_INITIALIZER;
  }
  function(type);
  emitBytes(OP_METHOD, constant);
}

static void classDeclaration() {
  consume(TOKEN_IDENTIFIER, "Expect class name.");
  Token className = parser.previous;   //记录类名
  //定义类名：begin
  uint8_t nameConstant = identifierConstant(&parser.previous);
  declareVariable();

  emitBytes(OP_CLASS, nameConstant);
  defineVariable(nameConstant);
  //定义类名：end

  //插入链表（链栈）
  ClassCompiler classCompiler;
  classCompiler.hasSuperclass = false;
  classCompiler.enclosing = currentClass;
  currentClass = &classCompiler;

  if (match(TOKEN_LESS)) {   //类的继承
    consume(TOKEN_IDENTIFIER, "Expect superclass name.");
    variable(false);   //放出的字节码能将父类加载到栈上
    if (identifiersEqual(&className, &parser.previous)) {
      error("A class can't inherit from itself.");
    }
    beginScope(); //如果我们在同一个**局部作用域**中声明两个类，每个类都要新创建一个局部作用域来存储超类
    //存储超类的局部变量名总为super，如果我们不为每个类创建局部作用域，那么这些变量就会发生冲突
    
    addLocal(syntheticToken("super")); //自己造一个token：“super”，加入locals数组
    //该语句配合之前的variable调用相当于凭空造了一个名为super的局部变量，super在栈和locals数组中的位置也是对应的
    //该局部变量对应的值就是父类的class对象——objClass

    defineVariable(0);     //标记super局部变量为已初始化
    namedVariable(className, false);
    emitByte(OP_INHERIT);
    classCompiler.hasSuperclass = true;
  }

  namedVariable(className, false);  //用于放出 getop字节码，将类放在栈顶，用于之后将类和方法绑定。不这么做方法找不到类

  consume(TOKEN_LEFT_BRACE, "Expect '{' before class body.");
  while (!check(TOKEN_RIGHT_BRACE) && !check(TOKEN_EOF)) {
    method();
  }
  consume(TOKEN_RIGHT_BRACE, "Expect '}' after class body.");
  emitByte(OP_POP); //将类从栈中pop出
  if (classCompiler.hasSuperclass) { //在所有method定义后结束作用域，
    endScope();                      //这样所有的methods就可以通过闭包上值的机制访问到super
  }
  currentClass = currentClass->enclosing;//pop that compiler off the stack and restore the enclosing one.
}

//当碰到局部变量的定义时，在编译层面，只会把局部变量（name，depth）加入Locals数组中
//在字节码层面，不会为局部变量生成任何字节码，只处理初始化局部变量的表达式
//在运行时层面，只会把初始化局部变量的表达式的值留在 运行时栈 上
//局部变量在Locals数组中的索引，就是局部变量的值在运行时栈上的索引
static void varDeclaration() {
  uint8_t global = parseVariable("Expect variable name."); //global即在常量数组中的索引，局部变量变量返回0

  //先把标识符的值算出
  if (match(TOKEN_EQUAL)) {
    expression();
  } else {
    emitByte(OP_NIL);
  }
  consume(TOKEN_SEMICOLON,
          "Expect ';' after variable declaration.");
  //再定义标识符
  defineVariable(global); //全局变量生成字节码，局部变量仅标记为已初始化
}

static void expressionStatement() {
  expression();
  consume(TOKEN_SEMICOLON, "Expect ';' after expression.");
  emitByte(OP_POP); //pop出表达式留在栈上的值
}

static void forStatement() {
//> for-begin-scope
  beginScope();
//< for-begin-scope
  consume(TOKEN_LEFT_PAREN, "Expect '(' after 'for'.");

//> for-initializer
  if (match(TOKEN_SEMICOLON)) {
    // No initializer.
  } else if (match(TOKEN_VAR)) {
    varDeclaration();
  } else {
    expressionStatement();
  }
//< for-initializer

  int loopStart = currentChunk()->count;

//> for-exit
  int exitJump = -1;
  if (!match(TOKEN_SEMICOLON)) {
    expression();
    consume(TOKEN_SEMICOLON, "Expect ';' after loop condition.");

    // Jump out of the loop if the condition is false.
    exitJump = emitJump(OP_JUMP_IF_FALSE);  //当且仅当有条件子句的时候，才会插入一个用于退出的跳转字节码
    emitByte(OP_POP); // Condition.
  }

//< for-exit

//> for-increment
  if (!match(TOKEN_RIGHT_PAREN)) {
    int bodyJump = emitJump(OP_JUMP);
    int incrementStart = currentChunk()->count;
    expression();
    emitByte(OP_POP);
    consume(TOKEN_RIGHT_PAREN, "Expect ')' after for clauses.");

    emitLoop(loopStart);
    loopStart = incrementStart;
    patchJump(bodyJump);
  }
//< for-increment

  statement();
  emitLoop(loopStart);
//> exit-jump

  if (exitJump != -1) { //有条件子句时才执行
    patchJump(exitJump);
    emitByte(OP_POP);
  }

//< exit-jump
//> for-end-scope
  endScope();
}

static void ifStatement() {
  consume(TOKEN_LEFT_PAREN, "Expect '(' after 'if'.");
  expression();
  consume(TOKEN_RIGHT_PAREN, "Expect ')' after condition."); 

  int thenJump = emitJump(OP_JUMP_IF_FALSE);
  emitByte(OP_POP); //将栈上存有的if语句的真值表达式的值pop出——语句无痕于栈，但如果真值为假，该语句就不会执行
  statement();

  int elseJump = emitJump(OP_JUMP);

  patchJump(thenJump);
  if (match(TOKEN_ELSE)) statement();
  emitByte(OP_POP);//若真值为假，在这里将栈上存有的if语句的真值表达式的值pop出
  patchJump(elseJump);
}

static void printStatement() {
  expression();
  consume(TOKEN_SEMICOLON, "Expect ';' after value.");
  emitByte(OP_PRINT);
}

//函数的return逻辑：user写的return语句正常编译，在函数最结尾插入一个作用是返回空值的字节码（该字节码不一定会被执行）
static void returnStatement() {
  if (current->type == TYPE_SCRIPT) {
    error("Can't return from top-level code.");
  }
  if (match(TOKEN_SEMICOLON)) { //无返回值函数
    emitReturn();
  } else {                      //有返回值函数
    if (current->type == TYPE_INITIALIZER) {  //禁止initializer返回任何值
      error("Can't return a value from an initializer.");
    }
    expression();
    consume(TOKEN_SEMICOLON, "Expect ';' after return value.");
    emitByte(OP_RETURN);
  }
}

static void whileStatement() {
  int loopStart = currentChunk()->count;

  consume(TOKEN_LEFT_PAREN, "Expect '(' after 'while'.");
  expression();
  consume(TOKEN_RIGHT_PAREN, "Expect ')' after condition.");

  int exitJump = emitJump(OP_JUMP_IF_FALSE);
  emitByte(OP_POP);
  statement();

  emitLoop(loopStart);

  patchJump(exitJump);
  emitByte(OP_POP);
}

static void synchronize() {
  parser.panicMode = false;

  while (parser.current.type != TOKEN_EOF) {
    if (parser.previous.type == TOKEN_SEMICOLON) return;
    switch (parser.current.type) {
      case TOKEN_CLASS:
      case TOKEN_FUN:
      case TOKEN_VAR:
      case TOKEN_FOR:
      case TOKEN_IF:
      case TOKEN_WHILE:
      case TOKEN_PRINT:
      case TOKEN_RETURN:
        return;

      default:
        ; // Do nothing.
    }

    advance();
  }
}

static void declaration() {
  if (match(TOKEN_CLASS)) {
    classDeclaration();
  } else if (match(TOKEN_FUN)) {
    funDeclaration();
  } else if (match(TOKEN_VAR)) {
    varDeclaration();
  } else {
    statement(); //每一个statement最终都不能在stack留下任何东西
  }
  if (parser.panicMode) synchronize();
}

//语句无痕于栈
static void statement() {
  if (match(TOKEN_PRINT)) {
    printStatement();
  } else if (match(TOKEN_FOR)) {
    forStatement(); 
  } else if (match(TOKEN_IF)) {
    ifStatement();
  } else if (match(TOKEN_RETURN)) {
    returnStatement();
  } else if (match(TOKEN_WHILE)) {
    whileStatement();
  } else if (match(TOKEN_LEFT_BRACE)) {
    beginScope();
    block();
    endScope();
  } else {
    expressionStatement();
  }
}


ObjFunction* compile(const char* source) {
  initScanner(source);
  Compiler compiler;   //明明有全局变量current了，为什么在这里还要有一个
  initCompiler(&compiler, TYPE_SCRIPT); //因为这个函数中，current指向了这个局部变量，该局部变量是主compiler，等碰到函数还会有其他compiler
  
  parser.hadError = false;
  parser.panicMode = false;
  advance();
  while (!match(TOKEN_EOF)) {
    declaration();
  }
  ObjFunction* function = endCompiler();
  return parser.hadError ? NULL : function;
}

void markCompilerRoots() {
  Compiler* compiler = current;
  while (compiler != NULL) { //标记编译期的compiler链表中的函数对象
    markObject((Obj*)compiler->function);
    compiler = compiler->enclosing;
  }
}