#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "parser.h"
#include "token.h"
#include "ast.h"
/* Рекурсивный спуск. Каждая функция = одно правило EBNF из ТЗ.
   Все конструкторы возвращают NULL при нехватке памяти — ошибка
   пробрасывается через parser_fail. */

Parser parser_new(TokVec *vec) {
    Parser p;
    p.vec    = vec;
    p.cursor = 0;
    p.failed = 0;
    return p;
}

static CmdNode *node_logic_new(CmdKind kind, CmdNode *lhs, CmdNode *rhs, SepOp op) {
    CmdNode *n = malloc(sizeof(*n));
    if (!n) return NULL;
    n->kind = kind;
    n->logic.lhs = lhs;
    n->logic.rhs = rhs;
    n->logic.op  = op;
    return n;
}

static CmdNode *node_atom_new(CmdNode *redirects, char **argv, int argc) {
    CmdNode *n = malloc(sizeof(*n));
    if (!n){
	    return NULL;
    }
    n->kind = CMD_ATOM;
    n->atom.argv = malloc(sizeof(char *) * (argc + 1));
    if (!n->atom.argv) { free(n); return NULL; }
    for (int i = 0; i < argc; ++i) {
        n->atom.argv[i] = strdup(argv[i]);
        if (!n->atom.argv[i]) {
            for (int j = 0; j < i; ++j) free(n->atom.argv[j]);
            free(n->atom.argv);
            free(n);
            return NULL;
        }
    }
    n->atom.argv[argc] = NULL;
    n->atom.redirects = redirects;
    n->atom.argc = argc;
    return n;
}

static CmdNode *node_redirect_new(CmdNode *next, const char *path, RedirectKind k) {
    CmdNode *n = malloc(sizeof(*n));
    if (!n) return NULL;
    n->kind = CMD_REDIRECT;
    n->redirect.next  = next;
    n->redirect.path  = strdup(path);
    if (!n->redirect.path) { free(n); return NULL; }
    n->redirect.rkind = k;
    return n;
}

static CmdNode *node_group_new(CmdNode *body, CmdNode *redirects) {
    CmdNode *n = malloc(sizeof(*n));
    if (!n) return NULL;
    n->kind = CMD_GROUP;
    n->group.body      = body;
    n->group.redirects = redirects;
    return n;
}


static SepOp op_of(Token t) {
    switch (t.kind) {
        case TOK_OROR:   return SEP_OR;
        case TOK_ANDAND: return SEP_AND;
        case TOK_SEMI:   return SEP_SEQ;
        case TOK_BAR:    return SEP_PIPE;
        case TOK_BAR_AMP:return SEP_PIPE_BOTH;
        case TOK_AMP:    return SEP_BG;
        default:
            fprintf(stderr, "parser: unknown sep op\n");
            exit(1);
    }
}

static RedirectKind rkind_of(Token t) {
    switch (t.kind) {
        case TOK_LT:      return RD_IN;
        case TOK_GT:      return RD_OUT;
        case TOK_GTGT:    return RD_APPEND;
        case TOK_AMP_GT:  return RD_BOTH_OUT;
        case TOK_LTGT:    return RD_RW;
        case TOK_AMP_GTGT:return RD_BOTH_APPEND;
        default:
            fprintf(stderr, "parser: unknown redirect\n");
            exit(1);
    }
}

/* list = and_or , { ( ";" | "&" ) , [ and_or ] } */
CmdNode *rule_seq(Parser *p) {
    CmdNode *lhs = rule_logic(p);
    if (p->failed) { ast_free(lhs); return NULL; }

    while (parser_match(p, TOK_SEMI) || parser_match(p, TOK_AMP)) {
        SepOp op = op_of(parser_prev(p));
        CmdNode *rhs = NULL;
        if (!parser_check(p, TOK_END) && !parser_check(p, TOK_RP)) {
            rhs = rule_logic(p);
            if (p->failed) { ast_free(rhs); ast_free(lhs); return NULL; }
        }
        CmdNode *n = node_logic_new(CMD_SEQ, lhs, rhs, op);
        if (!n) { parser_fail(p, "out of memory"); ast_free(lhs); ast_free(rhs); return NULL; }
        lhs = n;
    }
    return lhs;
}

/* and_or = pipeline , { ( "&&" | "||" ) , pipeline } */
CmdNode *rule_logic(Parser *p) {
    CmdNode *lhs = rule_pipe(p);
    if (p->failed) { ast_free(lhs); return NULL; }

    while (parser_match(p, TOK_ANDAND) || parser_match(p, TOK_OROR)) {
        SepOp op = op_of(parser_prev(p));
        CmdNode *rhs = rule_pipe(p);
        if (!rhs || p->failed) {
            parser_fail(p, "expected pipeline after logical operator");
            ast_free(lhs); ast_free(rhs);
            return NULL;
        }
        CmdNode *n = node_logic_new(CMD_LOGIC, lhs, rhs, op);
        if (!n) { parser_fail(p, "out of memory"); ast_free(lhs); ast_free(rhs); return NULL; }
        lhs = n;
    }
    return lhs;
}

/* pipeline = command , { "|" , command } */
CmdNode *rule_pipe(Parser *p) {
    CmdNode *lhs = rule_cmd(p);
    if (p->failed) { ast_free(lhs); return NULL; }

    while (parser_match(p, TOK_BAR) || parser_match(p, TOK_BAR_AMP)) {
        SepOp op = op_of(parser_prev(p));
        CmdNode *rhs = rule_cmd(p);
        if (!rhs || p->failed) {
            parser_fail(p, "expected command after pipe");
            ast_free(lhs); ast_free(rhs);
            return NULL;
        }
        CmdNode *n = node_logic_new(CMD_PIPE, lhs, rhs, op);
        if (!n) { parser_fail(p, "out of memory"); ast_free(lhs); ast_free(rhs); return NULL; }
        lhs = n;
    }
    return lhs;
}

/* command = simple | subshell */
CmdNode *rule_cmd(Parser *p) {
    if (p->failed) return NULL;
    if (parser_match(p, TOK_LP))
        return rule_group(p);
    return rule_atom(p);
}

/* subshell = "(" , list , ")" , { redirection } */
CmdNode *rule_group(Parser *p) {
    CmdNode *body = rule_seq(p);
    if (p->failed) { ast_free(body); return NULL; }

    if (!parser_match(p, TOK_RP)) {
        parser_fail(p, "expected ')' after subshell");
        ast_free(body);
        return NULL;
    }

    CmdNode *redirects = rule_redirect(p);
    if (p->failed) { ast_free(body); ast_free(redirects); return NULL; }

    CmdNode *n = node_group_new(body, redirects);
    if (!n) { parser_fail(p, "out of memory"); ast_free(body); ast_free(redirects); return NULL; }
    return n;
}

/* redirection = op , word */
CmdNode *rule_redirect(Parser *p) {
    if (p->failed) return NULL;
    if (!(parser_match(p, TOK_LT) || parser_match(p, TOK_GT) ||
          parser_match(p, TOK_GTGT) || parser_match(p, TOK_LTGT) ||
          parser_match(p, TOK_AMP_GT) || parser_match(p, TOK_AMP_GTGT)))
        return NULL;

    RedirectKind k = rkind_of(parser_prev(p));
    if (!parser_check(p, TOK_TEXT)) {
        parser_fail(p, "expected filename after redirection");
        return NULL;
    }
    Token fname = *parser_step(p);
    CmdNode *next = rule_redirect(p);
    if (p->failed) { ast_free(next); return NULL; }

    CmdNode *n = node_redirect_new(next, fname.text, k);
    if (!n) { parser_fail(p, "out of memory"); ast_free(next); return NULL; }
    return n;
}

/* simple = { redirection } , word , { word | redirection } */
CmdNode *rule_atom(Parser *p) {
    CmdNode *first_redir = rule_redirect(p);
    if (p->failed) { ast_free(first_redir); return NULL; }

    if (!parser_check(p, TOK_TEXT)) {
        parser_fail(p, "expected command name");
        ast_free(first_redir);
        return NULL;
    }
    Token cmd = *parser_step(p);

    CmdNode *last_redir = first_redir;
    int cap = 4, len = 0;
    char **argv = malloc(sizeof(char *) * cap);
    if (!argv) { parser_fail(p, "out of memory"); ast_free(first_redir); return NULL; }

    argv[len++] = strdup(cmd.text);

    while (last_redir && last_redir->redirect.next)
        last_redir = last_redir->redirect.next;

    while (parser_check(p, TOK_TEXT) || parser_check(p, TOK_LT) ||
           parser_check(p, TOK_GT) || parser_check(p, TOK_GTGT) ||
           parser_check(p, TOK_LTGT) || parser_check(p, TOK_AMP_GT) ||
           parser_check(p, TOK_AMP_GTGT)) {

        if (parser_check(p, TOK_LT) || parser_check(p, TOK_GT) ||
            parser_check(p, TOK_GTGT) || parser_check(p, TOK_LTGT) ||
            parser_check(p, TOK_AMP_GT) || parser_check(p, TOK_AMP_GTGT)) {

            CmdNode *r = rule_redirect(p);
            if (p->failed) {
                for (int i = 0; i < len; ++i) free(argv[i]);
                free(argv);
                ast_free(first_redir);
                return NULL;
            }
            if (!last_redir) first_redir = r;
            else last_redir->redirect.next = r;
            last_redir = r;
            while (last_redir->redirect.next) last_redir = last_redir->redirect.next;
        } else {
            if (len >= cap) {
                cap *= 2;
                char **nv = realloc(argv, sizeof(char *) * cap);
                if (!nv) { parser_fail(p, "out of memory"); goto fail; }
                argv = nv;
            }
            argv[len++] = strdup(parser_step(p)->text);
        }
    }

    CmdNode *atom = node_atom_new(first_redir, argv, len);
    for (int i = 0; i < len; ++i) free(argv[i]);
    free(argv);
    if (!atom) { parser_fail(p, "out of memory"); ast_free(first_redir); return NULL; }
    return atom;

fail:
    for (int i = 0; i < len; ++i) free(argv[i]);
    free(argv);
    ast_free(first_redir);
    return NULL;
}

/* Главная точка входа: разобрать list и убедиться, что достигли конца. */
CmdNode *parser_run(Parser *p) {
    CmdNode *root = rule_seq(p);
    if (p->failed) { ast_free(root); return NULL; }
    parser_expect(p, TOK_END);
    if (p->failed) { ast_free(root); return NULL; }
    return root;
}

Token parser_peek(Parser *p, int offset) {
    if (p->cursor + offset >= p->vec->count) {
        Token eof = { TOK_END, NULL, 0 };
        return eof;
    }
    return p->vec->items[p->cursor + offset];
}

Token parser_prev(Parser *p) {
    if (p->cursor - 1 < 0) {
        fprintf(stderr, "parser: prev on empty\n");
        exit(1);
    }
    return p->vec->items[p->cursor - 1];
}

int parser_check(Parser *p, TokKind k) {
    return parser_peek(p, 0).kind == k;
}

int parser_match(Parser *p, TokKind k) {
    if (!parser_check(p, k)) return 0;
    parser_step(p);
    return 1;
}

Token *parser_step(Parser *p) {
    if (p->cursor < p->vec->count) p->cursor++;
    return &p->vec->items[p->cursor - 1];
}

void parser_expect(Parser *p, TokKind k) {
    if (!parser_match(p, k))
        parser_fail(p, "unexpected token");
}

void parser_fail(Parser *p, const char *msg) {
    if (!p->failed) {
        p->failed = 1;
        fprintf(stderr, "ash: syntax error: %s\n", msg);
    }
}
