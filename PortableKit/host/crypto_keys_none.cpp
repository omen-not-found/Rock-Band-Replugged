// No keys at all, for a program made to be handed to players without any
// (PORTABLEKIT_NO_KEYS): it takes an executable that is already decrypted,
// and keeps saves unencrypted. crypto_keys_builtin.cpp is the other choice.
#include "crypto_keys.hpp"

namespace portablekit {

const CryptoKeys *crypto_keys() { return nullptr; }
bool keys_come_from_keys_file() { return false; }

} // namespace portablekit
