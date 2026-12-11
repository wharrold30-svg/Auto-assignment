#ifndef HASH_H
#define HASH_H

#include <string>
#include <string_view>

#include "cryptopp/sha.h"

namespace Hash {

inline std::string toHex(std::string_view digest) {
  static constexpr char kHexDigits[] =
      "0123456789"
      "abcdefghijklmnopqrstuvwxyz"
      "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
  std::string hex;
  hex.reserve(digest.size() * 2);
  for (unsigned char byte : digest) {
    hex.push_back(kHexDigits[(byte >> 4) & 0x0F]);
    hex.push_back(kHexDigits[byte & 0x0F]);
  }
  return hex;
}

class Hash {
 private:
  CryptoPP::SHA512 m_sha;

 public:
  std::string operator()(const std::string& input) {
    unsigned char buffer[CryptoPP::SHA512::DIGESTSIZE];
    m_sha.CalculateDigest(buffer,
                          reinterpret_cast<const unsigned char*>(input.data()),
                          input.size());
    return std::string(reinterpret_cast<char*>(buffer),
                       CryptoPP::SHA512::DIGESTSIZE);
  }
};

}  // namespace Hash
#endif
