#pragma once

#include "token.h"

/* Состояние лексера: исходная строка, курсор, длина, флаг ошибки. */
typedef struct {
    const char *src;
    int         cursor;
    int         size;
    int         failed;
} Lexer;

Lexer  lexer_new(const char *input);
TokVec lex_scan(Lexer *lx);

Token  lex_next(Lexer *lx);
Token  lex_read_text(Lexer *lx);
Token  lex_read_op(Lexer *lx);
char  *lex_read_quoted(Lexer *lx);

char   lex_peek(Lexer *lx, int offset);
void   lex_step(Lexer *lx, int count);
int    lex_match(Lexer *lx, char expected);
int    lex_eof(Lexer *lx);

void   lex_fail(Lexer *lx, const char *msg);
void   tokens_dump(const TokVec *v);
