#include "repl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <termios.h>
#include <errno.h>
#include <ctype.h>

extern int is_interactive;

void tty_write_all(const char *buf, size_t len) {
    while (len > 0) {
        ssize_t n = write(STDERR_FILENO, buf, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return;
        }
        buf += n;
        len -= (size_t)n;
    }
}

void prompt_build(char *out, size_t cap, int continuation) {
    if (continuation) {
        snprintf(out, cap, "> ");
        return;
    }
    char cwd[4096];
    if (!getcwd(cwd, sizeof(cwd)))
        snprintf(out, cap, "ash$ ");
    else
        snprintf(out, cap, "[ash %s]$ ", cwd);
}

void line_redraw(const char *prompt, const char *line, size_t len, size_t cursor) {
    tty_write_all("\r", 1);
    tty_write_all(prompt, strlen(prompt));
    tty_write_all(line, len);
    tty_write_all("\033[K", 3);
    if (cursor < len) {
        char move[32];
        int n = snprintf(move, sizeof(move), "\033[%zuD", len - cursor);
        if (n > 0 && (size_t)n < sizeof(move))
            tty_write_all(move, (size_t)n);
    }
}

int line_read_raw(char *line, size_t cap, int continuation) {
    struct termios orig, raw;
    if (tcgetattr(STDIN_FILENO, &orig) < 0) { perror("tcgetattr"); return -1; }

    raw = orig;
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) < 0) { perror("tcsetattr"); return -1; }

    char prompt[4096];
    prompt_build(prompt, sizeof(prompt), continuation);
    tty_write_all(prompt, strlen(prompt));

    size_t len = 0, cursor = 0;
    int result = 1;
    line[0] = '\0';

    while (1) {
        unsigned char ch;
        ssize_t n = read(STDIN_FILENO, &ch, 1);
        if (n < 0) { if (errno == EINTR) continue; result = -1; break; }
        if (n == 0 || ch == 4) { result = (len == 0) ? 0 : 1; break; }
	if (ch == 3) {  /* Ctrl-C: отбросить строку, новое приглашение */
	    tty_write_all("^C\n", 3);
	    len = 0;
	    cursor = 0;
	    line[0] = '\0';
	    tty_write_all(prompt, strlen(prompt));
	    continue;
}
        if (ch == '\r' || ch == '\n') { tty_write_all("\n", 1); break; }

        if (ch == 27) {
            unsigned char seq[2];
            if (read(STDIN_FILENO, &seq[0], 1) == 1 && seq[0] == '[' &&
                read(STDIN_FILENO, &seq[1], 1) == 1) {
                if (seq[1] == 'D' && cursor > 0) {
                    --cursor;
                    line_redraw(prompt, line, len, cursor);
                } else if (seq[1] == 'C' && cursor < len) {
                    ++cursor;
                    line_redraw(prompt, line, len, cursor);
                }
            }
            continue;
        }

        if (ch == 8 || ch == 127) {
            if (cursor > 0) {
                memmove(line + cursor - 1, line + cursor, len - cursor + 1);
                --cursor; --len;
                line_redraw(prompt, line, len, cursor);
            }
            continue;
        }

        if (ch >= 32 && ch <= 126 && len + 1 < cap) {
            memmove(line + cursor + 1, line + cursor, len - cursor + 1);
            line[cursor++] = (char)ch;
            ++len;
            line_redraw(prompt, line, len, cursor);
        }
    }

    if (result == 0) tty_write_all("\n", 1);
    if (tcsetattr(STDIN_FILENO, TCSANOW, &orig) < 0) { perror("tcsetattr"); return -1; }
    return result;
}

int line_read(char *line, size_t cap, int continuation) {
    if (!is_interactive){
        return fgets(line, (int)cap, stdin) ? 1 : 0;
    }

    int r = line_read_raw(line, cap, continuation);
    if (r != 1) return r;

    size_t len = strlen(line);
    if (len + 1 >= cap) return -1;
    line[len++] = '\n';
    line[len] = '\0';
    return 1;
}

/* Определить, нужно ли читать продолжение: незакрытая кавычка,
   незакрытая скобка, висящий оператор. */
int line_needs_more(char *line) {
    size_t len = strlen(line);
    char quote = '\0';
    int paren = 0, trailing_op = 0;
    char last_op[4] = "";

    for (size_t i = 0; i < len; ++i) {
        char c = line[i];
        if (quote) {
            if (quote == '"' && c == '\\' && i + 1 < len) { ++i; continue; }
            if (c == quote) { quote = '\0'; trailing_op = 0; }
            continue;
        }
        if (c == '#' && (i == 0 || isspace((unsigned char)line[i - 1]) ||
                         strchr("|&;()<>\n", line[i - 1]))) break;
        if (c == '\\') {
            if (i + 1 < len && line[i + 1] == '\n') {
                if (i + 2 == len) return 1;
                ++i; continue;
            }
            if (i + 1 == len) return 1;
            ++i; trailing_op = 0; continue;
        }
        if (c == '\'' || c == '"') { quote = c; trailing_op = 0; continue; }
        if (c == '(') { ++paren; strcpy(last_op, "("); trailing_op = 1; continue; }
        if (c == ')') { if (paren > 0) --paren; trailing_op = 0; continue; }
        if (c == '|' || c == '&' || c == '<' || c == '>') {
            size_t s = i;
            while (i + 1 < len && (line[i + 1] == '|' || line[i + 1] == '&' ||
                                   line[i + 1] == '<' || line[i + 1] == '>')) ++i;
            size_t l = i - s + 1;
            if (l > sizeof(last_op) - 1) l = sizeof(last_op) - 1;
            memcpy(last_op, line + s, l);
            last_op[l] = '\0';
            trailing_op = 1; continue;
        }
        if (c == ';') { strcpy(last_op, ";"); trailing_op = 1; continue; }
        if (!isspace((unsigned char)c)) trailing_op = 0;
    }

    if (quote || paren > 0) return 1;
    if (trailing_op &&
        (strcmp(last_op, "|") == 0 || strcmp(last_op, "|&") == 0 ||
         strcmp(last_op, "||") == 0 || strcmp(last_op, "&&") == 0 ||
         strcmp(last_op, "<") == 0 || strcmp(last_op, ">") == 0 ||
         strcmp(last_op, ">>") == 0 || strcmp(last_op, "<>") == 0 ||
         strcmp(last_op, "&>") == 0 || strcmp(last_op, "&>>") == 0))
        return 1;
    return 0;
}

/* Убрать \ перед \n (продолжение строки), если \ не экранирован
   и не внутри одинарных кавычек. */
int line_unfold(char *line) {
    size_t len = strlen(line);
    if (len < 2 || line[len - 1] != '\n') return 0;

    size_t s = len - 1;
    while (s > 0 && line[s - 1] == '\\') --s;
    size_t slashes = len - 1 - s;
    if (slashes == 0 || slashes % 2 == 0) return 0;

    char quote = '\0';
    for (size_t i = 0; i < s; ++i) {
        char c = line[i];
        if (quote == '\'') { if (c == '\'') quote = '\0'; continue; }
        if (quote == '"') {
            if (c == '\\' && i + 1 < s) ++i;
            else if (c == '"') quote = '\0';
        } else if (c == '\'' || c == '"') quote = c;
        else if (c == '\\' && i + 1 < s) ++i;
    }
    if (quote == '\'') return 0;
    line[len - 2] = '\0';
    return 1;
}
