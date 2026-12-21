#include <stdlib.h>
#include "token.h"

void token_free(Token *t) {
    if (t && t->text) {
        free(t->text);
        t->text = NULL;
    }
}

void tokvec_free(TokVec *v) {
    for (int i = 0; i < v->count; ++i)
        token_free(&v->items[i]);
    free(v->items);
    v->items = NULL;
    v->count = 0;
    v->limit = 0;
}

char *tokkind_name(TokKind k) {
    switch (k) {
        case TOK_TEXT:     return "text";
        case TOK_BAR:      return "|";
        case TOK_BAR_AMP:  return "|&";
        case TOK_AMP:      return "&";
        case TOK_SEMI:     return ";";
        case TOK_ANDAND:   return "&&";
        case TOK_OROR:     return "||";
        case TOK_LP:       return "(";
        case TOK_RP:       return ")";
        case TOK_LT:       return "<";
        case TOK_GT:       return ">";
        case TOK_GTGT:     return ">>";
        case TOK_AMP_GT:   return "&>";
        case TOK_LTGT:     return "<>";
        case TOK_AMP_GTGT: return "&>>";
        case TOK_END:      return "end";
        default:           return "?";
    }
}
