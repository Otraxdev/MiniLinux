#include <string.h>

#include "../term/read_secret.h"
#include "../users/auth.h"
#include "registry.h"

int cmd_passwd(Context& ctx, int, char**) {
  char a[65], b[65];
  ctx.term.print("Changing password for root.\r\nNew password: ");
  if (!read_secret(ctx.term, a, sizeof(a))) return 1;
  ctx.term.print("Retype new password: ");
  if (!read_secret(ctx.term, b, sizeof(b))) return 1;
  bool same = strcmp(a, b) == 0;
  size_t len = strlen(a);
  memset(b, 0, sizeof(b));
  if (!same) {
    ctx.term.print("passwd: passwords do not match; password unchanged\r\n");
    memset(a, 0, sizeof(a));
    return 1;
  }
  if (len < 8) {
    ctx.term.print("passwd: use at least 8 characters; password unchanged\r\n");
    memset(a, 0, sizeof(a));
    return 1;
  }
  bool ok = auth::set_password(a);
  memset(a, 0, sizeof(a));
  ctx.term.print(ok ? "passwd: password updated successfully\r\n"
                   : "passwd: could not save the password\r\n");
  return ok ? 0 : 1;
}
