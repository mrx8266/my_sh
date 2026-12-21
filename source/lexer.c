#include <string.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include "token.h"
#include "lexer.h"

/* Множество метасимволов, разделяющих слова. */
static const char OP_SET[] = "|&;<>()";

static int is_op_char(char c) {
    return c != '\0' && strchr(OP_SET, c) != NULL;
}

static int is_text_start(char c) {
    return c != '\0' && !isspace((unsigned char)c) && !is_op_char(c);
}

Lexer lexer_new(const char *input) {
    Lexer lx;
    lx.src    = input;
    lx.cursor = 0;
    lx.size   = (int)strlen(input);
    lx.failed = 0;
    return lx;
}

/* Главный цикл лексинга: последовательно выдаём токены до TOK_END. */
TokVec lex_scan(Lexer *lx) {
    TokVec v;
    v.count = 0;
    v.limit = 4;
    v.items = malloc(sizeof(Token) * v.limit);
    if (!v.items) { perror("lexer: malloc"); exit(1); }

    while (!lx->failed) {
        Token t = lex_next(lx);
        if (v.count >= v.limit) {
            v.limit *= 2;
            v.items = realloc(v.items, sizeof(Token) * v.limit);
            if (!v.items) { perror("lexer: realloc"); exit(1); }
        }
        v.items[v.count++] = t;
        if (t.kind == TOK_END) break;
    }

    if (lx->failed) {
        free(v.items);
        v.items = NULL;
        v.count = v.limit = 0;
    }
    return v;
}

/* Выдать следующий токен: пропустить пробелы, выбрать слово или оператор. */
Token lex_next(Lexer *lx) {
    while (!lex_eof(lx) && isspace((unsigned char)lex_peek(lx, 0)))
        lex_step(lx, 1);

    Token t;
    t.kind = TOK_END;
    t.text = NULL;
    t.size = 0;

    if (lx->failed || lex_eof(lx) || lex_peek(lx, 0) == '#')
        return t;

    if (is_text_start(lex_peek(lx, 0)))
        return lex_read_text(lx);

    return lex_read_op(lx);
}

/* Читаем текст в кавычках. Внутри "..." обрабатываем \\ и \".
   Внутри '...' — всё буквально. */
char *lex_read_quoted(Lexer *lx) {
    char quote = lex_peek(lx, 0);
    lex_step(lx, 1);
    int start = lx->cursor;

    while (lex_peek(lx, 0) != quote && !lex_eof(lx)) {
        if (quote == '"' && lex_peek(lx, 0) == '\\' &&
            (lex_peek(lx, 1) == '\\' || lex_peek(lx, 1) == quote)) {
            lex_step(lx, 1);
        }
        lex_step(lx, 1);
    }

    if (lex_eof(lx)) {
        lex_fail(lx, "unclosed quote");
        return NULL;
    }
    lex_step(lx, 1); /* закрывающая кавычка */

    int end = lx->cursor - 1;
    char *buf = malloc((size_t)(end - start) + 1);
    if (!buf) { perror("lexer: malloc"); exit(1); }

    int j = 0;
    for (int i = start; i < end; ++i) {
        if (quote == '"' && lx->src[i] == '\\' &&
            (lx->src[i + 1] == '\\' || lx->src[i + 1] == quote)) {
            ++i;
        }
        buf[j++] = lx->src[i];
    }
    buf[j] = '\0';
    return buf;
}

/* Слово: обычные символы, кавычки (склеиваются в одно слово),
   экранирование \ вне кавычек. */
Token lex_read_text(Lexer *lx) {
    Token t;
    t.kind = TOK_TEXT;

    int cap = 32, len = 0;
    char *buf = malloc((size_t)cap);
    if (!buf) { perror("lexer: malloc"); exit(1); }

    while (!lex_eof(lx)) {
        char c = lex_peek(lx, 0);
        if (isspace((unsigned char)c) || is_op_char(c))
            break;

        if (c == '\'' || c == '"') {
            char *part = lex_read_quoted(lx);
            if (lx->failed) {
                free(buf);
                free(part);
                t.kind = TOK_END;
                return t;
            }
            int plen = (int)strlen(part);
            if (len + plen + 1 >= cap) {
                while (len + plen + 1 >= cap) cap *= 2;
                buf = realloc(buf, (size_t)cap);
                if (!buf) { perror("lexer: realloc"); exit(1); }
            }
            memcpy(buf + len, part, (size_t)plen);
            len += plen;
            free(part);
            continue;
        }

        if (c == '\\') {
            lex_step(lx, 1);
            c = lex_peek(lx, 0);
            if (c == '\n') { lex_step(lx, 1); continue; }
            if (lex_eof(lx)) { buf[len++] = '\\'; break; }
            if (len + 2 >= cap) {
                cap *= 2;
                buf = realloc(buf, (size_t)cap);
                if (!buf) { perror("lexer: realloc"); exit(1); }
            }
            buf[len++] = c;
            lex_step(lx, 1);
            continue;
        }

        if (len + 2 >= cap) {
            cap *= 2;
            buf = realloc(buf, (size_t)cap);
            if (!buf) { perror("lexer: realloc"); exit(1); }
        }
        buf[len++] = c;
        lex_step(lx, 1);
    }

    buf[len] = '\0';
    t.text = buf;
    t.size = len;
    return t;
}

/* Оператор: читаем всю последовательность метасимволов,
   затем классифицируем по длине и содержимому. */
Token lex_read_op(Lexer *lx) {
    int start = lx->cursor;
    while (!lex_eof(lx) && is_op_char(lex_peek(lx, 0)))
        lex_step(lx, 1);

    Token t;
    t.size = lx->cursor - start;
    t.text = strndup(lx->src + start, (size_t)t.size);

    switch (t.text[0]) {
        case '|':
            if (t.size == 1) t.kind = TOK_BAR;
            else if (t.size == 2 && t.text[1] == '&') t.kind = TOK_BAR_AMP;
            else t.kind = TOK_OROR;
            break;
        case '&':
            if (t.size == 1) t.kind = TOK_AMP;
            else if (t.size == 3 && strncmp(t.text, "&>>", 3) == 0) t.kind = TOK_AMP_GTGT;
            else if (t.text[1] == '>') t.kind = TOK_AMP_GT;
            else t.kind = TOK_ANDAND;
            break;
        case '>':
            t.kind = (t.size == 1) ? TOK_GT : TOK_GTGT;
            break;
        case '<':
            t.kind = (t.size == 1) ? TOK_LT : TOK_LTGT;
            break;
        case ';': t.kind = TOK_SEMI; break;
        case '(': t.kind = TOK_LP;   break;
        case ')': t.kind = TOK_RP;   break;
        default:
            lex_fail(lx, "unknown operator");
            t.kind = TOK_END;
    }
    return t;
}

char lex_peek(Lexer *lx, int offset) {
    int i = lx->cursor + offset;
    if (i >= lx->size) return '\0';
    return lx->src[i];
}

void lex_step(Lexer *lx, int count) { lx->cursor += count; }

int lex_match(Lexer *lx, char expected) {
    return !lex_eof(lx) && lex_peek(lx, 0) == expected;
}

int lex_eof(Lexer *lx) { return lx->cursor >= lx->size; }

void lex_fail(Lexer *lx, const char *msg) {
    if (!lx->failed) {
        fprintf(stderr, "ash: syntax error: %s\n", msg);
        lx->failed = 1;
    }
}

void tokens_dump(const TokVec *v) {
    for (int i = 0; i < v->count; ++i) {
        const Token *t = &v->items[i];
        printf("[%d] %-8s text='%s' size=%d\n",
               i, tokkind_name(t->kind), t->text ? t->text : "", t->size);
    }
}
