#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include "lexer.h"
#include "parser.h"
#include "executor.h"
#include "ast.h"

const char *sep_name(SepOp op) {
    switch (op) {
        case SEP_OR:        return "||";
        case SEP_AND:       return "&&";
        case SEP_SEQ:       return ";";
        case SEP_PIPE:      return "|";
        case SEP_PIPE_BOTH: return "|&";
        case SEP_BG:        return "&";
        default:            return "?";
    }
}

const char *redirect_name(RedirectKind k) {
    switch (k) {
        case RD_IN:          return "<";
        case RD_OUT:         return ">";
        case RD_APPEND:      return ">>";
        case RD_RW:          return "<>";
        case RD_BOTH_OUT:    return "&>";
        case RD_BOTH_APPEND: return "&>>";
        default:             return "?";
    }
}

static void pad(int n) {
    for (int i = 0; i < n; ++i) putchar(' ');
}

void ast_dump(CmdNode *node, int indent) {
    if (!node) return;
    pad(indent * 2);

    switch (node->kind) {
        case CMD_SEQ:
            printf("SEQ (%s)\n", sep_name(node->logic.op));
            ast_dump(node->logic.lhs, indent + 1);
            ast_dump(node->logic.rhs, indent + 1);
            break;

        case CMD_LOGIC:
            printf("LOGIC (%s)\n", sep_name(node->logic.op));
            ast_dump(node->logic.lhs, indent + 1);
            ast_dump(node->logic.rhs, indent + 1);
            break;

        case CMD_PIPE:
            printf("PIPE (%s)\n", sep_name(node->logic.op));
            ast_dump(node->logic.lhs, indent + 1);
            ast_dump(node->logic.rhs, indent + 1);
            break;

        case CMD_ATOM:
            printf("ATOM (argc=%d)\n", node->atom.argc);
            for (int i = 0; i < node->atom.argc; ++i) {
                pad((indent + 1) * 2);
                printf("argv[%d]=\"%s\"\n", i, node->atom.argv[i]);
            }
            if (node->atom.redirects) {
                pad((indent + 1) * 2);
                printf("redirects:\n");
                ast_dump(node->atom.redirects, indent + 2);
            }
            break;

        case CMD_REDIRECT:
            printf("REDIRECT (%s -> \"%s\")\n",
                   redirect_name(node->redirect.rkind),
                   node->redirect.path ? node->redirect.path : "NULL");
            ast_dump(node->redirect.next, indent);
            break;

        case CMD_GROUP:
            printf("GROUP\n");
            pad((indent + 1) * 2);
            printf("body:\n");
            ast_dump(node->group.body, indent + 2);
            if (node->group.redirects) {
                pad((indent + 1) * 2);
                printf("redirects:\n");
                ast_dump(node->group.redirects, indent + 2);
            }
            break;

        case CMD_WORD:
            printf("WORD \"%s\"\n", node->word.text ? node->word.text : "");
            break;

        default:
            printf("UNKNOWN\n");
    }
}

void ast_free(CmdNode *node) {
    if (!node) return;
    switch (node->kind) {
        case CMD_SEQ:
        case CMD_LOGIC:
        case CMD_PIPE:
            ast_free(node->logic.lhs);
            ast_free(node->logic.rhs);
            break;
        case CMD_ATOM:
            ast_free(node->atom.redirects);
            for (int i = 0; i < node->atom.argc; ++i)
                free(node->atom.argv[i]);
            free(node->atom.argv);
            break;
        case CMD_REDIRECT:
            ast_free(node->redirect.next);
            free(node->redirect.path);
            break;
        case CMD_GROUP:
            ast_free(node->group.body);
            ast_free(node->group.redirects);
            break;
        case CMD_WORD:
            free(node->word.text);
            break;
    }
    free(node);
}
