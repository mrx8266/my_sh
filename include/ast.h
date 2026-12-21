#pragma once

// Виды узлов дерева разбора
typedef enum {
    CMD_SEQ,       /* последовательность: ; или & */
    CMD_LOGIC,     /* && или || */
    CMD_PIPE,      /* | или |& */
    CMD_ATOM,      /* простая команда */
    CMD_WORD,      /* слово (используется редко) */
    CMD_GROUP,     /* подстановка в скобках */
    CMD_REDIRECT   /* перенаправление */
} CmdKind;

// Разделители в seq/logic 
typedef enum {
    SEP_OR,        /* || */
    SEP_AND,       /* && */
    SEP_SEQ,       /* ;  */
    SEP_PIPE,      /* |  */
    SEP_PIPE_BOTH, /* |& */
    SEP_BG         /* &  */
} SepOp;

// Виды перенаправлени 
typedef enum {
    RD_IN,           /* <   */
    RD_OUT,          /* >   */
    RD_APPEND,       /* >>  */
    RD_RW,           /* <>  */
    RD_BOTH_OUT,     /* &>  */
    RD_BOTH_APPEND   /* &>> */
} RedirectKind;

typedef struct CmdNode {
    CmdKind kind;
    union {
        struct {
            struct CmdNode *lhs;
            struct CmdNode *rhs;
            SepOp           op;
        } logic;

        struct {
            struct CmdNode *redirects;
            char          **argv;
            int             argc;
        } atom;

        struct {
            struct CmdNode *next;
            char           *path;
            RedirectKind    rkind;
        } redirect;

        struct {
            struct CmdNode *body;
            struct CmdNode *redirects;
        } group;

        struct {
            char *text;
        } word;
    };
} CmdNode;

const char *sep_name(SepOp op);
const char *redirect_name(RedirectKind k);
void        ast_dump(CmdNode *node, int indent);
void        ast_free(CmdNode *node);
