#pragma once

#include "ast.h"
#include "token.h"

typedef struct {
    TokVec *vec;
    int     cursor;
    int     failed;
} Parser;

Parser   parser_new(TokVec *vec);
CmdNode *parser_run(Parser *p);

CmdNode *rule_seq(Parser *p);
CmdNode *rule_logic(Parser *p);
CmdNode *rule_pipe(Parser *p);
CmdNode *rule_cmd(Parser *p);
CmdNode *rule_group(Parser *p);
CmdNode *rule_atom(Parser *p);
CmdNode *rule_redirect(Parser *p);

Token    parser_peek(Parser *p, int offset);
Token    parser_prev(Parser *p);
int      parser_check(Parser *p, TokKind k);
int      parser_match(Parser *p, TokKind k);
Token   *parser_step(Parser *p);
void     parser_expect(Parser *p, TokKind k);
void     parser_fail(Parser *p, const char *msg);
