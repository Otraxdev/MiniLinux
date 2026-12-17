#pragma once
// Splits a command line into argv in place. Supports "double" and 'single'
// quotes and backslash escapes. An unquoted > or >> becomes its own token,
// pointing at kRedirectOut / kRedirectAppend (compare the pointers).
// Returns argc, -1 if too many args, -2 on an unterminated quote.
extern const char kRedirectOut[];
extern const char kRedirectAppend[];

int tokenize(char* line, char** argv, int max_args);
