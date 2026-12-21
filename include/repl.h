#pragma once

#include <stddef.h>

/* Модуль интерактивного чтения строки. Вынесен из main.c,
   чтобы main.c занимался только диспетчеризацией. */

void  tty_write_all(const char *buf, size_t len);
void  prompt_build(char *out, size_t cap, int continuation);
void  line_redraw(const char *prompt, const char *line, size_t len, size_t cursor);

int   line_read_raw(char *line, size_t cap, int continuation);
int   line_read(char *line, size_t cap, int continuation);

int   line_needs_more(char *line);
int   line_unfold(char *line);
