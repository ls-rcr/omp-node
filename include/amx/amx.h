#pragma once

#include <stdint.h>
#include <stdlib.h>

#if defined _WIN32 || defined WIN32
  #include <malloc.h>
#else
  #include <alloca.h>
#endif

#if defined _WIN32 || defined WIN32
  #define AMXAPI __cdecl
#else
  #define AMXAPI
#endif

#define AMX_NATIVE_CALL AMXAPI

#ifndef FAR
  #define FAR
#endif

#ifndef PAWN_CELL_SIZE
  #define PAWN_CELL_SIZE 32
#endif

#if PAWN_CELL_SIZE == 32
  typedef int32_t  cell;
  typedef uint32_t ucell;
#elif PAWN_CELL_SIZE == 64
  typedef int64_t  cell;
  typedef uint64_t ucell;
#endif

struct tagAMX;
typedef struct tagAMX AMX;

typedef cell (AMXAPI *AMX_NATIVE)(struct tagAMX* amx, const cell* params);
typedef int  (AMXAPI *AMX_CALLBACK)(struct tagAMX* amx, cell index, cell* result, const cell* params);
typedef int  (AMXAPI *AMX_DEBUG)(struct tagAMX* amx);

typedef struct tagAMX_NATIVE_INFO {
  const char FAR* name;
  AMX_NATIVE func;
} AMX_NATIVE_INFO;

#define AMX_USERNUM 4

typedef struct tagAMX_HEADER {
  int32_t  size;
  uint16_t magic;
  char     file_version;
  char     amx_version;
  int16_t  flags;
  int16_t  defsize;
  int32_t  cod;
  int32_t  dat;
  int32_t  hea;
  int32_t  stp;
  int32_t  cip;
  int32_t  publics;
  int32_t  natives;
  int32_t  libraries;
  int32_t  pubvars;
  int32_t  tags;
  int32_t  nametable;
} AMX_HEADER;

typedef struct tagAMX {
  unsigned char FAR* base;
  unsigned char FAR* data;
  AMX_CALLBACK callback;
  AMX_DEBUG debug;
  cell cip;
  cell frm;
  cell hea;
  cell hlw;
  cell stk;
  cell stp;
  int flags;
  long usertags[AMX_USERNUM];
  void FAR* userdata[AMX_USERNUM];
  int error;
  int paramcount;
  cell pri;
  cell alt;
  cell reset_stk;
  cell reset_hea;
  cell sysreq_d;
} AMX;

#define AMX_ERR_NONE      0
#define AMX_ERR_EXIT      1
#define AMX_ERR_ASSERT    2
#define AMX_ERR_STACKERR  3
#define AMX_ERR_BOUNDS    4
#define AMX_ERR_MEMACCESS 5
#define AMX_ERR_INVINSTR  6
#define AMX_ERR_STACKLOW  7
#define AMX_ERR_HEAPLOW   8
#define AMX_ERR_CALLBACK  9
#define AMX_ERR_NATIVE    10
#define AMX_ERR_DIVIDE    11
#define AMX_ERR_SLEEP     12
#define AMX_ERR_INVSTATE  13
#define AMX_ERR_MEMORY    16
#define AMX_ERR_FORMAT    17
#define AMX_ERR_VERSION   18
#define AMX_ERR_NOTFOUND  19
#define AMX_ERR_INDEX     20
#define AMX_ERR_DEBUG     21
#define AMX_ERR_INIT      22
#define AMX_ERR_USERDATA  23
#define AMX_ERR_INIT_JIT  24
#define AMX_ERR_PARAMS    25
#define AMX_ERR_DOMAIN    26
#define AMX_ERR_GENERAL   27

#define amx_ftoc(f) (*(cell*)(void*)&(f))
#define amx_ctof(c) (*(float*)(void*)&(c))

#define amx_Address(amx, addr) \
  ((cell*)(void*)((unsigned char*)((amx)->base) + (int)(((AMX_HEADER*)((amx)->base))->dat) + (int)(addr)))

#define amx_StrParam(amx, param, result) \
  do { \
    int result##_length_; \
    amx_StrLen(amx_Address((amx), (param)), &result##_length_); \
    if (result##_length_ > 0 && \
        ((result) = (char*)alloca((result##_length_ + 1) * sizeof(*(result)))) != NULL) \
      amx_GetString((char*)(result), amx_Address((amx), (param)), \
                    sizeof(*(result)) > 1, result##_length_ + 1); \
    else \
      (result) = NULL; \
  } while (0)

uint16_t* AMXAPI amx_Align16(uint16_t* v);
uint32_t* AMXAPI amx_Align32(uint32_t* v);
int AMXAPI amx_Allot(AMX* amx, int cells, cell* amx_addr, cell** phys_addr);
int AMXAPI amx_Callback(AMX* amx, cell index, cell* result, const cell* params);
int AMXAPI amx_Cleanup(AMX* amx);
int AMXAPI amx_Clone(AMX* amxClone, AMX* amxSource, void* data);
int AMXAPI amx_Exec(AMX* amx, cell* retval, int index);
int AMXAPI amx_FindNative(AMX* amx, const char* name, int* index);
int AMXAPI amx_FindPublic(AMX* amx, const char* funcname, int* index);
int AMXAPI amx_FindPubVar(AMX* amx, const char* varname, cell* amx_addr);
int AMXAPI amx_FindTagId(AMX* amx, cell tag_id, char* tagname);
int AMXAPI amx_Flags(AMX* amx, uint16_t* flags);
int AMXAPI amx_GetAddr(AMX* amx, cell amx_addr, cell** phys_addr);
int AMXAPI amx_GetNative(AMX* amx, int index, char* funcname);
int AMXAPI amx_GetNativeByIndex(AMX const* amx, int index, AMX_NATIVE_INFO* ret);
int AMXAPI amx_GetPublic(AMX* amx, int index, char* funcname);
int AMXAPI amx_GetPubVar(AMX* amx, int index, char* varname, cell* amx_addr);
int AMXAPI amx_GetString(char* dest, const cell* source, int use_wchar, size_t size);
int AMXAPI amx_GetTag(AMX* amx, int index, char* tagname, cell* tag_id);
int AMXAPI amx_GetUserData(AMX* amx, long tag, void** ptr);
int AMXAPI amx_Init(AMX* amx, void* program);
int AMXAPI amx_InitJIT(AMX* amx, void* reloc_table, void* native_code);
int AMXAPI amx_MakeAddr(AMX* amx, cell* phys_addr, cell* amx_addr);
int AMXAPI amx_MemInfo(AMX* amx, long* codesize, long* datasize, long* stackheap);
int AMXAPI amx_NameLength(AMX* amx, int* length);
AMX_NATIVE_INFO* AMXAPI amx_NativeInfo(const char* name, AMX_NATIVE func);
int AMXAPI amx_NumNatives(AMX* amx, int* number);
int AMXAPI amx_NumPublics(AMX* amx, int* number);
int AMXAPI amx_NumPubVars(AMX* amx, int* number);
int AMXAPI amx_NumTags(AMX* amx, int* number);
int AMXAPI amx_Push(AMX* amx, cell value);
int AMXAPI amx_PushArray(AMX* amx, cell* amx_addr, cell** phys_addr, const cell array[], int numcells);
int AMXAPI amx_PushString(AMX* amx, cell* amx_addr, cell** phys_addr, const char* string, int pack, int use_wchar);
int AMXAPI amx_PushStringLen(AMX* amx, cell* amx_addr, cell** phys_addr, const char* string, int length, int pack, int use_wchar);
int AMXAPI amx_RaiseError(AMX* amx, int error);
int AMXAPI amx_Register(AMX* amx, const AMX_NATIVE_INFO* nativelist, int number);
int AMXAPI amx_Release(AMX* amx, cell amx_addr);
int AMXAPI amx_SetCallback(AMX* amx, AMX_CALLBACK callback);
int AMXAPI amx_SetDebugHook(AMX* amx, AMX_DEBUG debug);
int AMXAPI amx_SetString(cell* dest, const char* source, int pack, int use_wchar, size_t size);
int AMXAPI amx_SetStringLen(cell* dest, const char* source, int length, int pack, int use_wchar, size_t size);
int AMXAPI amx_SetUserData(AMX* amx, long tag, void* ptr);
int AMXAPI amx_StrLen(const cell* cstring, int* length);
int AMXAPI amx_StrSize(const cell* cstr, int* length);
int AMXAPI amx_UTF8Check(const char* string, int* length);
int AMXAPI amx_UTF8Get(const char* string, const char** endptr, cell* value);
int AMXAPI amx_UTF8Len(const cell* cstr, int* length);
int AMXAPI amx_UTF8Put(char* string, char** endptr, int maxchars, cell value);
void AMXAPI amx_Swap32(uint32_t* v);
