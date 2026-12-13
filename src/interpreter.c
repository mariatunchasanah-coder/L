#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <setjmp.h>
#include "../include/value.h"
#include "../include/lexer.h"
#include "../include/parser.h"
#include "../include/interpreter.h"

/* ===== interpreter.c =====
   Lihat interpreter.h untuk catatan arsitektur. */

/* ===== State posisi & kontrol alur eksekusi (dipakai parser.c) ===== */
int pos = 0;
int should_return = 0;
Value return_value;
int should_break = 0;
int should_continue = 0;

/* ===== Error handling ===== */
jmp_buf* errorJumpStack = NULL;
int errorJumpCount = 0, errorJumpCap = 0;
char lastErrorMsg[1024];
int lastErrorLine = 0;

void pushErrorJump(jmp_buf* buf) {
    if (errorJumpCount >= errorJumpCap) {
        errorJumpCap = errorJumpCap ? errorJumpCap*2 : 8;
        errorJumpStack = realloc(errorJumpStack, sizeof(jmp_buf)*errorJumpCap);
    }
    memcpy(&errorJumpStack[errorJumpCount], buf, sizeof(jmp_buf));
    errorJumpCount++;
}
void popErrorJump() { if (errorJumpCount>0) errorJumpCount--; }

void errorAt(int line, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[900];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (errorJumpCount > 0) {
        snprintf(lastErrorMsg, sizeof(lastErrorMsg), "%s", buf);
        lastErrorLine = line;
        longjmp(errorJumpStack[errorJumpCount-1], 1);
    }
    fprintf(stderr, "\n*** ERROR pada baris %d: %s ***\n", line, buf);
    exit(1);
}

/* ===== Pre-scan: daftarkan fungsi & struct sebelum eksekusi ===== */
void preScanFunctions() {
    for (int i=0;i<tokenCount;i++) {
        if (tokens[i].type==TOK_FUNGSI) {
            if (tokens[i+1].type != TOK_NAMA) continue; /* lambda anonim, skip */
            char* fname = tokens[i+1].text;
            int p = i+2;
            if (tokens[p].type==TOK_KURUNG_BUKA) p++;
            char* params[16]; int pc=0;
            while (tokens[p].type != TOK_KURUNG_TUTUP) {
                if (tokens[p].type==TOK_NAMA && pc<16) params[pc++] = strdup(tokens[p].text);
                p++;
            }
            if (findFuncDef(fname)==NULL) addFuncDef(fname, params, pc, p+1);
        }
    }
}

/* v27.5: dua-pass karena "Objek Anak Dari Induk" butuh StructDef induk
   SUDAH terdaftar lengkap (field+metode ter-flatten) sebelum anak bisa
   di-flatten -- urutan definisi di source TIDAK dijamin induk duluan.
   Pass 1: kumpulkan definisi mentah tiap Objek (nama, parentName, field
   & metode MILIK SENDIRI saja, belum ter-flatten) ke array sementara.
   Pass 2: proses struct satu per satu memakai resolusi topologis
   sederhana (rekursif dengan guard siklus) supaya induk selalu
   di-addStructDef duluan sebelum anaknya. */
typedef struct {
    char* name;
    char* parentName; /* NULL kalau tidak ada Dari */
    char* ownFields[64]; int ownFieldCount;
    char* ownMethodNames[32]; int ownMethodFuncIndex[32]; int ownMethodCount;
    int processed; /* sudah di-addStructDef? guard supaya tidak dobel & deteksi siklus */
    int visiting;  /* sedang diproses di rekursi saat ini -> siklus kalau ketemu lagi */
} RawStructDef;

static RawStructDef g_rawStructs[128];
static int g_rawStructCount = 0;

static RawStructDef* findRawStruct(const char* name) {
    for (int i=0;i<g_rawStructCount;i++)
        if (strcmp(g_rawStructs[i].name, name)==0) return &g_rawStructs[i];
    return NULL;
}

/* Flatten satu RawStructDef menjadi StructDef terdaftar (addStructDef),
   memproses induknya dulu secara rekursif kalau belum. Return 1 kalau
   sukses, 0 kalau gagal (struct tidak ditemukan / siklus pewarisan). */
static int processRawStruct(RawStructDef* rs) {
    if (rs->processed) return 1;
    if (rs->visiting) {
        errorAt(0, "siklus pewarisan terdeteksi pada objek '%s'", rs->name);
        return 0;
    }
    rs->visiting = 1;

    char** fields; int fc = 0;
    char** methodNames; int* methodIdx; int mc = 0;
    StructDef* parentSd = NULL;

    if (rs->parentName) {
        RawStructDef* prs = findRawStruct(rs->parentName);
        if (!prs) {
            errorAt(0, "objek '%s' mewarisi dari '%s' yang tidak dikenal", rs->name, rs->parentName);
            rs->visiting = 0;
            return 0;
        }
        if (!processRawStruct(prs)) { rs->visiting = 0; return 0; }
        parentSd = findStructDef(rs->parentName);
    }

    /* field: field induk (sudah ter-flatten) duluan, lalu field milik
       sendiri yang BELUM ada namanya di warisan (hindari duplikat kalau
       anak menyebut ulang nama field yang sama). */
    int parentFieldCount = parentSd ? parentSd->fieldCount : 0;
    fields = malloc(sizeof(char*) * (parentFieldCount + rs->ownFieldCount + 1));
    for (int i=0;i<parentFieldCount;i++) fields[fc++] = strdup(parentSd->fieldNames[i]);
    for (int i=0;i<rs->ownFieldCount;i++) {
        int dup = 0;
        for (int k=0;k<fc;k++) if (strcmp(fields[k], rs->ownFields[i])==0) { dup = 1; break; }
        if (!dup) fields[fc++] = strdup(rs->ownFields[i]);
    }

    /* metode: metode induk (ter-flatten) duluan, override kalau anak
       definisikan ulang nama yang sama (funcIndex anak dipakai, posisi
       tetap seperti urutan induk supaya predictable), lalu metode baru
       milik anak ditambahkan di akhir. */
    int parentMethodCount = parentSd ? parentSd->methodCount : 0;
    methodNames = malloc(sizeof(char*) * (parentMethodCount + rs->ownMethodCount + 1));
    methodIdx = malloc(sizeof(int) * (parentMethodCount + rs->ownMethodCount + 1));
    for (int i=0;i<parentMethodCount;i++) {
        methodNames[mc] = strdup(parentSd->methodNames[i]);
        methodIdx[mc] = parentSd->methodFuncIndex[i];
        int ovIdx = -1;
        for (int k=0;k<rs->ownMethodCount;k++)
            if (strcmp(rs->ownMethodNames[k], parentSd->methodNames[i])==0) { ovIdx = k; break; }
        if (ovIdx >= 0) methodIdx[mc] = rs->ownMethodFuncIndex[ovIdx];
        mc++;
    }
    for (int i=0;i<rs->ownMethodCount;i++) {
        int alreadyIn = 0;
        for (int k=0;k<mc;k++) if (strcmp(methodNames[k], rs->ownMethodNames[i])==0) { alreadyIn = 1; break; }
        if (!alreadyIn) {
            methodNames[mc] = strdup(rs->ownMethodNames[i]);
            methodIdx[mc] = rs->ownMethodFuncIndex[i];
            mc++;
        }
    }

    char** ownMethodNamesCopy = malloc(sizeof(char*) * (rs->ownMethodCount > 0 ? rs->ownMethodCount : 1));
    for (int i=0;i<rs->ownMethodCount;i++) ownMethodNamesCopy[i] = strdup(rs->ownMethodNames[i]);

    addStructDef(rs->name, rs->parentName, fields, fc, methodNames, methodIdx, mc,
                 ownMethodNamesCopy, rs->ownMethodCount);
    rs->visiting = 0;
    rs->processed = 1;
    return 1;
}

void preScanStructs() {
    g_rawStructCount = 0;
    /* pass 1: kumpulkan definisi mentah (field & metode milik sendiri
       saja), belum ada flattening di sini. */
    for (int i=0;i<tokenCount;i++) {
        if (tokens[i].type==TOK_OBJEK) {
            char* name = tokens[i+1].text;
            if (findRawStruct(name) || findStructDef(name)) continue; /* sudah ada, skip */
            int p = i+2;
            char* parentName = NULL;
            if (tokens[p].type==TOK_DARI) {
                p++;
                parentName = strdup(tokens[p].text);
                p++;
            }
            if (tokens[p].type==TOK_KURAWAL_BUKA) p++;
            RawStructDef rs; memset(&rs, 0, sizeof(rs));
            rs.name = strdup(name);
            rs.parentName = parentName;
            while (tokens[p].type != TOK_KURAWAL_TUTUP) {
                if (tokens[p].type==TOK_METODE) {
                    p++;
                    char* mname = strdup(tokens[p].text);
                    p++;
                    char* params[16]; int pc=0;
                    if (tokens[p].type==TOK_KURUNG_BUKA) p++;
                    while (tokens[p].type != TOK_KURUNG_TUTUP) {
                        if (tokens[p].type==TOK_NAMA && pc<16) params[pc++] = strdup(tokens[p].text);
                        p++;
                    }
                    int bodyStart = p+1;
                    int bodyEnd = findMatchingBrace(bodyStart);
                    char synthName[256];
                    snprintf(synthName, sizeof(synthName), "%s#%s", name, mname);
                    int fidx = addFuncDef(synthName, params, pc, bodyStart);
                    if (rs.ownMethodCount<32) {
                        rs.ownMethodNames[rs.ownMethodCount] = mname;
                        rs.ownMethodFuncIndex[rs.ownMethodCount] = fidx;
                        rs.ownMethodCount++;
                    }
                    p = bodyEnd + 1;
                    continue;
                }
                if (tokens[p].type==TOK_NAMA && rs.ownFieldCount<64) rs.ownFields[rs.ownFieldCount++] = strdup(tokens[p].text);
                p++;
            }
            if (g_rawStructCount < 128) g_rawStructs[g_rawStructCount++] = rs;
        }
    }
    /* pass 2: flatten tiap struct, induk diproses dulu secara rekursif
       (processRawStruct) supaya urutan definisi di source tidak masalah. */
    for (int i=0;i<g_rawStructCount;i++) processRawStruct(&g_rawStructs[i]);
}

/* ===== Entry point utama ===== */
void run() {
    /* currentScope sudah = globalScope dari initScopes() di main.c; top
       level program harus jalan LANGSUNG di globalScope (bukan
       child-nya), supaya var global benar-benar masuk globalScope dan
       terlihat oleh fungsi bernama lain (yang selalu lexical terhadap
       globalScope). Lihat callUserFunction di parser.c. */
    preScanFunctions();
    preScanStructs();
    pos = 0;
    while (curTok()->type != TOK_AKHIR) parseStatement();
}
