#include "core/activation_tokens.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace pcwl {

ActivationTokens::ActivationTokens(size_t capacity) : capacity_(std::max<size_t>(capacity, 1)) {
    std::random_device device;
    std::seed_seq seed{device(), device(), device(), device()};
    random_.seed(seed);
}

std::string ActivationTokens::issue() {
    char text[33];
    std::snprintf(text, sizeof text, "%016llx%016llx", static_cast<unsigned long long>(random_()),
                  static_cast<unsigned long long>(random_()));
    add(text);
    return text;
}

void ActivationTokens::add(std::string token) {
    tokens_.push_back(std::move(token));
    if (tokens_.size() > capacity_) tokens_.pop_front();
}

bool ActivationTokens::take(const std::string& token) {
    auto found = std::find(tokens_.begin(), tokens_.end(), token);
    if (found == tokens_.end()) return false;
    tokens_.erase(found);
    return true;
}

}  // namespace pcwl
