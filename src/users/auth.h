#pragma once
// Login password for the "root" user, stored as a salted, iterated SHA-256
// hash in NVS. On first boot a random initial password is created and shown
// on the serial console and the setup page until the user changes it.
#include <Arduino.h>

namespace auth {

void begin();                                     // creates the initial password if needed
bool check(const char* user, const char* password);
bool set_password(const char* password);          // also clears the initial password
String initial_password();                        // "" once the user has changed it

}  // namespace auth
