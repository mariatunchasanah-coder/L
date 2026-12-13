#ifndef BAHASAKU_VALUE_H
#define BAHASAKU_VALUE_H

/* ===== value.h =====
   Tipe data inti bahasaku: Value (nilai runtime), Scope (environment
   lexical, heap-allocated dengan parent chain sejak v0.13), Closure
   (instance fungsi + environment tertangkap), FuncDef (definisi kode
   fungsi/metode), StructDef (definisi objek + daftar metodenya).

   Catatan arsitektur (diperbarui v20): Scope SEKARANG BENAR-BENAR
   dibebaskan via reference counting (lihat releaseScope di value.c) --
   begitu refCount sebuah Scope jatuh ke 0, struktur Scope itu sendiri
   (array vars dan nama tiap variabelnya) langsung di-free(), dan
   parent-nya ikut dilepas satu refcount (bisa memicu pembebasan
   berantai). Ini AMAN karena semua pemegang Scope* (Closure->env,
   currentScope/parentEnv sementara di call stack C) sudah konsisten
   lewat mekanisme retain/release yang sama sejak v0.13 -- tidak ada
   jalur yang menyimpan Scope* tanpa menaikkan refCount-nya duluan.
   Diverifikasi dengan AddressSanitizer pada closure tunggal, closure
   mutable, closure berbagi environment, dan 500 closure independen
   sekaligus -- semuanya bersih tanpa use-after-free/double-free.

   Yang BELUM diaudit dan SENGAJA TIDAK disentuh: isi Value di dalam
   setiap Var (field str/arr/fields/dictKeys dkk). Value sering disalin
   by-value ke banyak tempat (argumen, return, elemen array/kamus)
   tanpa jejak kepemilikan yang jelas, jadi releaseScope() hanya
   membebaskan struktur Scope-nya sendiri, bukan isi Value di
   dalamnya. Ini artinya string/array/objek yang pernah dibuat selama
   program berjalan masih bisa bocor jika tidak ada bagian lain yang
   memegangnya -- tapi kebocoran Scope itu sendiri (dulu O(n) per
   pemanggilan fungsi/metode) sudah hilang total, yang mana adalah
   sumber leak paling signifikan untuk simulasi berulang (lihat
   perbandingan sebelum/sesudah: 2 juta pemanggilan metode dulu makan
   ~2 GB RAM, sekarang konstan di ~2 MB). */

typedef struct Scope Scope;
typedef struct Closure Closure;

typedef struct Value {
    int type; /* 0=angka 1=teks 2=array 3=objek 4=null 5=fungsi 6=kamus */
    double num;
    char* str;
    struct Value* arr;
    int arrLen, arrCap;
    char** fieldNames;
    struct Value* fields;
    int fieldCount;
    char* className;
    Closure* closure; /* non-NULL jika Value ini sebuah closure sejati */
    char** dictKeys;
    struct Value* dictVals;
    int dictCount, dictCap;
} Value;

typedef struct { char* name; Value value; int isConst; } Var;

/* v0.13: Scope heap-allocated, bukan array flat global, dengan parent
   chain untuk lexical scoping sejati. */
struct Scope {
    Var* vars;
    int count;
    int cap;
    Scope* parent;
    int refCount;
};

/* v0.13: Closure memisahkan "definisi kode" (FuncDef, di bawah) dari
   "instance fungsi + environment tertangkap". Satu FuncDef (misal satu
   lambda dalam source code) bisa punya banyak Closure instance berbeda,
   masing-masing dengan env sendiri. */
struct Closure {
    int funcIndex; /* index ke funcDefs[] */
    Scope* env;    /* environment tempat lambda ini dibuat */
    int refCount;
};

typedef struct {
    char* name;
    char* params[16];
    int paramCount;
    int bodyStart; /* posisi token '{' pembuka tubuh fungsi */
} FuncDef;

/* v0.17: StructDef menyimpan field DAN daftar metode (nama + index ke
   funcDefs[], metode disimpan sebagai FuncDef biasa dengan nama sintetis
   "NamaStruct#NamaMetode").

   v27.5: pewarisan (Objek Anak Dari Induk { ... }). fieldNames dan
   methodNames di sini SUDAH DI-FLATTEN saat preScanStructs: field induk
   disalin duluan (lalu field anak menyusul, dedup by name), dan metode
   induk diwarisi kecuali anak mendefinisikan ulang nama yang sama (maka
   override punya anak yang dipakai). Jadi lookup field/metode tetap O(1)
   linear seperti sebelumnya, tidak ada chain lookup dinamis saat runtime.
   parentName disimpan sebagai STRING (bukan StructDef*) karena
   structDefs[] di-realloc tiap addStructDef -- pointer ke elemen lama
   bisa jadi dangling begitu array dipindah; findStructDef(name) dipanggil
   ulang tiap kali induk dibutuhkan (mis. Induk.Metode(...)). parentOwnMethodNames
   menyimpan daftar nama metode yang didefinisikan LANGSUNG di struct ini
   (bukan hasil warisan) -- dipakai untuk mencari implementasi versi induk
   saat statement 'Induk.Metode(...)' dieksekusi dari dalam sebuah override. */
typedef struct {
    char* name;
    char* parentName;        /* NULL = tidak punya induk */
    char** fieldNames;
    int fieldCount;
    char** methodNames;
    int* methodFuncIndex;
    int methodCount;
    char** ownMethodNames;    /* subset methodNames yang didefinisikan langsung di struct ini */
    int ownMethodCount;
} StructDef;

/* ===== Variabel global bersama (didefinisikan di value.c) ===== */
extern Scope* globalScope;
extern Scope* currentScope;

extern FuncDef* funcDefs;
extern int funcCount, funcCap;
extern int anonCounter;

extern StructDef* structDefs;
extern int structDefCount, structDefCap;

typedef struct { int bodyStart; int funcIndex; } LambdaCacheEntry;
extern LambdaCacheEntry* lambdaCache;
extern int lambdaCacheCount, lambdaCacheCap;

/* ===== Konstruktor Value ===== */
Value makeNumber(double n);
Value makeString(const char* s);
Value makeNull(void);
Value makeFunctionRef(const char* s);
Value makeArray(void);
void arrPush(Value* a, Value item);
Value makeClosureValue(int funcIndex, Scope* env);

/* ===== Kamus (dictionary/map) ===== */
Value makeDict(void);
int dictFindIndex(Value* d, const char* key);
void dictSet(Value* d, const char* key, Value val);
Value* dictFindPtr(Value* d, const char* key);
Value* dictGetOrInsertPtr(Value* d, const char* key);
int dictRemove(Value* d, const char* key);

/* ===== Operasi umum Value ===== */
int truthy(Value v);
void printValue(Value v);
int valueCompareDefault(Value a, Value b);
Value deepCopyValue(Value v);
Value concatValues(Value left, Value right);

/* v24: konversi Value apa pun (termasuk array/objek/kamus) menjadi
   representasi teksnya, dipakai oleh interpolasi string "{expr}" dan
   builtin Teks(). Format persis sama seperti printValue() tapi hasilnya
   dikembalikan sebagai Value string alih-alih dicetak ke stdout. */
Value valueToString(Value v);

/* ===== Scope (environment lexical) ===== */
Scope* createScope(Scope* parent);
void releaseScope(Scope* s);
void initScopes(void);
void pushScope(void);
void popScope(void);
Var* findInScope(Scope* s, const char* name);
Value* getVarPtr(const char* name);
int isVarConst(const char* name);
void declareVar(const char* name, Value val);
void declareConst(const char* name, Value val);

/* ===== Closure ===== */
Closure* createClosure(int funcIndex, Scope* env);
void retainClosure(Closure* c);
void releaseClosure(Closure* c);

/* ===== FuncDef registry ===== */
int addFuncDef(const char* name, char** params, int pc, int bodyStart);
FuncDef* findFuncDef(const char* name);
int findCachedLambda(int bodyStart);
void cacheLambda(int bodyStart, int funcIndex);

/* ===== StructDef registry ===== */
/* v27.5: parentName (boleh NULL), ownMethodNames/ownMethodCount (metode
   yang didefinisikan langsung di struct ini, dipakai untuk resolusi
   'Induk.Metode(...)') ditambahkan untuk mendukung pewarisan Objek. */
void addStructDef(const char* name, const char* parentName,
                  char** fields, int fcount,
                  char** methodNames, int* methodFuncIndex, int methodCount,
                  char** ownMethodNames, int ownMethodCount);
StructDef* findStructDef(const char* name);
/* Cari index funcDefs[] untuk metode bernama methodName yang
   didefinisikan LANGSUNG di struct 'fromStructName' (bukan warisan) --
   dipakai untuk 'Induk.Metode(...)': fromStructName = nama induk dari
   struct yang SEDANG menjalankan metodenya saat ini. Return -1 kalau
   tidak ada implementasi sendiri di struct itu (lanjut naik ke induknya
   lagi lewat parentName, dicoba oleh pemanggil). */
int findOwnMethodFuncIndex(const char* structName, const char* methodName);

#endif
