#include "ssh_server.h"

#include <lwip/sockets.h>
#include <stdarg.h>

#include "../hal/board.h"
#include "../users/auth.h"
#include "libssh_esp32.h"
#include <libssh/libssh.h>
#include <libssh/server.h>

namespace ssh {

static constexpr uint32_t kTaskStack = 16384;
static constexpr size_t kRxBuf = 512;
static constexpr size_t kTxBuf = 2048;
static constexpr int kMaxAuthFailures = 3;
// Failed logins in a row, across connections (reset by a successful login).
// Past kFreeFailures every new connection waits before it may try again, so
// reconnecting doesn't get around the 3 tries per connection.
static int g_failure_streak = 0;
static constexpr int kFreeFailures = 5;
static constexpr int kMaxLockoutSeconds = 60;
static constexpr int kLogLen = 128;

Server& server() {
  static Server instance;
  return instance;
}

// ---------------------------------------------------------------- SshTty
int SshTty::available() {
  Server& s = server();
  return s.connected_ ? (int)xStreamBufferBytesAvailable(s.rx_) : 0;
}

int SshTty::read() {
  uint8_t c;
  Server& s = server();
  if (s.connected_ && xStreamBufferReceive(s.rx_, &c, 1, 0) == 1) return c;
  return -1;
}

size_t SshTty::write(const uint8_t* buf, size_t n) {
  Server& s = server();
  if (!s.connected_) return n;  // client gone: drop output
  size_t sent = 0;
  while (sent < n && s.connected_) {
    sent += xStreamBufferSend(s.tx_, buf + sent, n - sent, pdMS_TO_TICKS(200));
  }
  return n;
}

bool SshTty::connected() { return server().connected_; }

// ---------------------------------------------------------------- Server
void Server::post(const char* fmt, ...) {
  char line[kLogLen];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(line, sizeof(line), fmt, ap);
  va_end(ap);
  if (log_q_) xQueueSend(log_q_, line, 0);
}

void Server::loop() {
  char line[kLogLen];
  while (log_q_ && xQueueReceive(log_q_, line, 0) == pdTRUE) {
    if (logger_) logger_(line);
  }
}

bool Server::start() {
  if (task_) return true;
  rx_ = xStreamBufferCreate(kRxBuf, 1);
  tx_ = xStreamBufferCreate(kTxBuf, 1);
  log_q_ = xQueueCreate(8, kLogLen);
  if (!rx_ || !tx_ || !log_q_) return false;
  return xTaskCreate(task_entry, "sshd", kTaskStack, this, 2, &task_) == pdPASS;
}

void Server::close_session() { close_requested_ = true; }

void Server::task_entry(void* arg) {
  static_cast<Server*>(arg)->run();
  vTaskDelete(nullptr);
}

bool Server::load_host_key() {
  ssh_key key = nullptr;
  String stored = hal::kv_get("ssh", "hostkey");
  if (!stored.length() ||
      ssh_pki_import_privkey_base64(stored.c_str(), nullptr, nullptr, nullptr, &key) != SSH_OK) {
    post("[ssh] Creating this board's SSH host key (first start only)...");
    if (ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &key) != SSH_OK) return false;
    char* pem = nullptr;
    if (ssh_pki_export_privkey_base64(key, nullptr, nullptr, nullptr, &pem) == SSH_OK) {
      hal::kv_set("ssh", "hostkey", pem);
      ssh_string_free_char(pem);
    }
  }

  ssh_key pub = nullptr;
  if (ssh_pki_export_privkey_to_pubkey(key, &pub) == SSH_OK) {
    unsigned char* hash = nullptr;
    size_t hlen = 0;
    if (ssh_get_publickey_hash(pub, SSH_PUBLICKEY_HASH_SHA256, &hash, &hlen) == 0) {
      char* fp = ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, hash, hlen);
      if (fp) {
        fingerprint_ = fp;
        ssh_string_free_char(fp);
      }
      ssh_clean_pubkey_hash(&hash);
    }
    ssh_key_free(pub);
  }
  host_key_ = key;
  return true;
}

static void peer_address(ssh_session s, char* out, size_t n) {
  snprintf(out, n, "?");
  struct sockaddr_storage addr;
  socklen_t len = sizeof(addr);
  if (getpeername(ssh_get_fd(s), (struct sockaddr*)&addr, &len) != 0) return;
  if (addr.ss_family == AF_INET) {
    inet_ntop(AF_INET, &((struct sockaddr_in*)&addr)->sin_addr, out, n);
  }
}

// Answers everything the client sends while the shell runs. Without this,
// libssh queues those messages unanswered: Termius, for one, opens extra
// channels (to run commands) and gives up on the whole connection after its
// timeout. Window resizes are accepted; everything else gets a polite "no".
static int on_session_message(ssh_session, ssh_message m, void*) {
  if (ssh_message_type(m) == SSH_REQUEST_CHANNEL &&
      ssh_message_subtype(m) == SSH_CHANNEL_REQUEST_WINDOW_CHANGE) {
    ssh_message_channel_request_reply_success(m);
    return 0;
  }
  return 1;  // libssh sends the default (failure) reply
}

// Password authentication. Returns true once the client is logged in.
bool Server::authenticate(void* session, const char* peer, char* user_out, size_t user_n) {
  ssh_session s = (ssh_session)session;
  int failures = 0;
  if (g_failure_streak >= kFreeFailures) {
    int wait = 5 * (g_failure_streak - kFreeFailures + 1);
    if (wait > kMaxLockoutSeconds) wait = kMaxLockoutSeconds;
    post("[ssh] %d failed logins in a row: %s waits %d s", g_failure_streak, peer, wait);
    vTaskDelay(pdMS_TO_TICKS(1000 * wait));
  }
  for (int messages = 0; messages < 30 && failures < kMaxAuthFailures; messages++) {
    ssh_message m = ssh_message_get(s);
    if (!m) return false;
    if (ssh_message_type(m) == SSH_REQUEST_AUTH &&
        ssh_message_subtype(m) == SSH_AUTH_METHOD_PASSWORD) {
      const char* user = ssh_message_auth_user(m);
      const char* pass = ssh_message_auth_password(m);
      if (user && pass && auth::check(user, pass)) {
        snprintf(user_out, user_n, "%s", user);
        g_failure_streak = 0;
        ssh_message_auth_reply_success(m, 0);
        ssh_message_free(m);
        return true;
      }
      failures++;
      g_failure_streak++;
      post("[ssh] Failed login for '%s' from %s", user ? user : "?", peer);
      vTaskDelay(pdMS_TO_TICKS(1000 * failures));  // slow down guessing
    }
    ssh_message_auth_set_methods(m, SSH_AUTH_METHOD_PASSWORD);
    ssh_message_reply_default(m);
    ssh_message_free(m);
  }
  return false;
}

void Server::run() {
  libssh_begin();
  ssh_init();
  if (!load_host_key()) {
    post("[ssh] Could not create a host key; SSH is off.");
    return;
  }
  ssh_bind bind = ssh_bind_new();
  int port = 22;
  ssh_bind_options_set(bind, SSH_BIND_OPTIONS_BINDPORT, &port);
  ssh_bind_options_set(bind, SSH_BIND_OPTIONS_IMPORT_KEY, (ssh_key)host_key_);
  if (ssh_bind_listen(bind) < 0) {
    post("[ssh] Could not listen on port 22: %s", ssh_get_error(bind));
    ssh_bind_free(bind);
    return;
  }
  post("[ssh] SSH server ready on port 22. Host key: %s", fingerprint_.c_str());

  for (;;) {
    ssh_session s = ssh_new();
    if (ssh_bind_accept(bind, s) != SSH_OK) {
      ssh_free(s);
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }
    char peer[48];
    peer_address(s, peer, sizeof(peer));
    // Send each keystroke echo immediately instead of batching small packets.
    int one = 1;
    setsockopt(ssh_get_fd(s), IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    ssh_channel chan = nullptr;
    char user[33] = "";
    if (ssh_handle_key_exchange(s) != SSH_OK) {
      post("[ssh] Handshake with %s failed: %s", peer, ssh_get_error(s));
    } else if (authenticate(s, peer, user, sizeof(user))) {
      // Wait for the client to open a session channel and ask for a shell.
      bool shell = false;
      for (int i = 0; i < 20 && !shell; i++) {
        ssh_message m = ssh_message_get(s);
        if (!m) break;
        int type = ssh_message_type(m), sub = ssh_message_subtype(m);
        if (!chan && type == SSH_REQUEST_CHANNEL_OPEN && sub == SSH_CHANNEL_SESSION) {
          chan = ssh_message_channel_request_open_reply_accept(m);
        } else if (chan && type == SSH_REQUEST_CHANNEL &&
                   (sub == SSH_CHANNEL_REQUEST_PTY || sub == SSH_CHANNEL_REQUEST_SHELL)) {
          ssh_message_channel_request_reply_success(m);
          if (sub == SSH_CHANNEL_REQUEST_SHELL) shell = true;
        } else {
          ssh_message_reply_default(m);
        }
        ssh_message_free(m);
      }

      if (chan && shell) {
        xStreamBufferReset(rx_);
        xStreamBufferReset(tx_);
        close_requested_ = false;
        connected_ = true;
        post("[ssh] %s logged in from %s (free heap: %u KB)", user, peer,
             (unsigned)(hal::heap_free() / 1024));
        ssh_set_message_callback(s, on_session_message, nullptr);

        uint8_t buf[256];
        const char* why = "logged out";
        for (;;) {
          if (close_requested_) break;
          if (!ssh_channel_is_open(chan)) { why = "channel closed by the client"; break; }
          if (ssh_channel_is_eof(chan)) { why = "client sent end-of-file"; break; }
          int n = ssh_channel_read_nonblocking(chan, buf, sizeof(buf), 0);
          if (n == SSH_ERROR) { why = ssh_get_error(s); break; }
          if (n == SSH_EOF) { why = "client sent end-of-file"; break; }
          if (n > 0) xStreamBufferSend(rx_, buf, n, pdMS_TO_TICKS(200));
          size_t out = xStreamBufferReceive(tx_, buf, sizeof(buf), pdMS_TO_TICKS(n > 0 ? 0 : 2));
          if (out > 0 && ssh_channel_write(chan, buf, out) == SSH_ERROR) {
            why = ssh_get_error(s);
            break;
          }
        }
        // Send whatever the shell still had queued (e.g. "logout").
        size_t out;
        while ((out = xStreamBufferReceive(tx_, buf, sizeof(buf), 0)) > 0) {
          ssh_channel_write(chan, buf, out);
        }
        connected_ = false;
        post("[ssh] %s from %s: session ended (%s).", user, peer, why && *why ? why : "connection error");
      }
    }

    if (chan) {
      ssh_channel_send_eof(chan);
      ssh_channel_close(chan);
      ssh_channel_free(chan);
    }
    ssh_disconnect(s);
    ssh_free(s);
  }
}

}  // namespace ssh
