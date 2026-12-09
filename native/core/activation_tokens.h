// xdg_activation_v1 tokens: random strings the compositor hands out and takes back once. Only the
// newest are kept, so a client asking for tokens it never uses cannot grow the set.
#pragma once

#include <cstddef>
#include <deque>
#include <random>
#include <string>

namespace pcwl {

class ActivationTokens {
public:
    explicit ActivationTokens(size_t capacity = 64);

    std::string issue();
    // Keeps a token made elsewhere (Android's, for a notification's click) as if issue() had made it.
    void add(std::string token);
    // True once for a token issue() returned and that is still kept.
    bool take(const std::string& token);

private:
    size_t capacity_;
    std::deque<std::string> tokens_;
    std::mt19937_64 random_;
};

}  // namespace pcwl
