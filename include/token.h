#pragma once

#include <stdlib.h>
#include <string.h>

/* Виды лексем. Текст (слово) и операторы. */
typedef enum {
    TOK_TEXT,       /* слово */

    /* операторы */
    TOK_BAR,        /* |   */
    TOK_BAR_AMP,    /* |&  */
    TOK_AMP,        /* &   */
    TOK_SEMI,       /* ;   */
    TOK_ANDAND,     /* &&  */
    TOK_OROR,       /* ||  */
    TOK_LP,         /* (   */
    TOK_RP,         /* )   */
    TOK_LT,         /* <   */
    TOK_GT,         /* >   */
    TOK_GTGT,       /* >>  */
    TOK_AMP_GT,     /* &>  */
    TOK_AMP_GTGT,   /* &>> */
    TOK_LTGT,       /* <>  */

    TOK_END         /* конец ввода */
} TokKind;

typedef struct {
    TokKind kind;
    char   *text;
    int     size;   /* длина лексемы */
} Token;

/* Динамический вектор токенов. */
typedef struct {
    Token *items;
    int    count;
    int    limit;
} TokVec;

void  token_free(Token *t);
void  tokvec_free(TokVec *v);
char *tokkind_name(TokKind k);
