#pragma once

#include "ast.h"

void signals_reset(void);

int run_node(CmdNode *node, int bg, char *cmd_line);
int run_seq(CmdNode *node, int bg, char *cmd_line);
int run_logic(CmdNode *node, int bg, char *cmd_line);
int run_pipe(CmdNode *node, int bg, char *cmd_line);
int run_atom(CmdNode *node, int bg, char *cmd_line);
int run_group(CmdNode *node, int bg, char *cmd_line);
