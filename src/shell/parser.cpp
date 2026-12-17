#include "parser.h"

const char kRedirectOut[] = ">";
const char kRedirectAppend[] = ">>";

int tokenize(char* s, char** argv, int max_args) {
  int argc = 0;
  char* w = s;  // write cursor; always at or behind s
  while (*s) {
    while (*s == ' ' || *s == '\t') s++;
    if (!*s) break;
    if (argc >= max_args) return -1;
    if (*s == '>') {
      s++;
      bool append = *s == '>';
      if (append) s++;
      argv[argc++] = (char*)(append ? kRedirectAppend : kRedirectOut);
      continue;
    }
    argv[argc++] = w;
    char quote = 0;
    const char* redirect = nullptr;  // operator glued to the word, e.g. echo hi>f
    while (*s) {
      char c = *s;
      if (quote) {
        if (c == quote) {
          quote = 0;
          s++;
          continue;
        }
        if (c == '\\' && quote == '"' && s[1]) c = *++s;
        *w++ = c;
        s++;
        continue;
      }
      if (c == ' ' || c == '\t') {
        s++;
        break;
      }
      if (c == '>') {
        s++;
        redirect = kRedirectOut;
        if (*s == '>') {
          s++;
          redirect = kRedirectAppend;
        }
        break;
      }
      if (c == '"' || c == '\'') {
        quote = c;
        s++;
        continue;
      }
      if (c == '\\' && s[1]) c = *++s;
      *w++ = c;
      s++;
    }
    if (quote) return -2;
    *w++ = 0;
    if (redirect) {
      if (argc >= max_args) return -1;
      argv[argc++] = (char*)redirect;
    }
  }
  return argc;
}
