# Security

MiniLinux gives a root shell over your network, so please read this before using it.

## How a board is protected

- **No shared default password.** Each board makes a random root password on its first
  boot. It is shown only on the serial console and on the setup page (to devices on the
  setup hotspot), and it must be changed at the first login. `passwd` requires 8+ characters.
- **Passwords are never stored in plain text:** salted, iterated SHA-256 in the chip's
  NVS storage, compared in constant time.
- **SSH only** (encrypted: curve25519 key exchange, ed25519 host key made on the board).
  3 password tries per connection, a growing delay after each failure, and a lockout of up
  to 60 s for every new connection after 5 failures in a row.
- The **setup hotspot** (`MiniLinux-Setup-XXXX`, WPA2) only runs while Wi-Fi is being set
  up, and its page only answers devices connected to the hotspot itself.
- Wi-Fi credentials are saved only after a successful connection. Telnet is not used.

## What you should do

- **Change the password** on the first login (you'll be asked to) and pick a good one.
- **Never forward port 22 of the board on your router** or put it on the internet. MiniLinux
  is meant for your home network. Use a VPN if you need access from outside.
- Check the host-key fingerprint printed on the serial console the first time you connect.
- Only use `nmap` on networks you own or are allowed to test.

## Reporting a problem

Found a vulnerability? Please open a GitHub security advisory on this repository
("Security" tab → "Report a vulnerability") instead of a public issue.
