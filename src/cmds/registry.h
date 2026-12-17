#pragma once
#include <stddef.h>
#include "../shell/context.h"

const Command* find_command(const char* name);
const Command* command_table(size_t* count);
int complete_command(const char* prefix, size_t len, const char** out, int max);
