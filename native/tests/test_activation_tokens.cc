#include <string>

#include "core/activation_tokens.h"
#include "tests/check.hh"

using namespace pcwl;

static void anIssuedTokenIsTakenOnce() {
    ActivationTokens tokens;
    std::string token = tokens.issue();
    CHECK(!token.empty());
    CHECK(tokens.take(token));
    CHECK(!tokens.take(token));
}

static void unknownTokensAreRefused() {
    ActivationTokens tokens;
    CHECK(!tokens.take("made-up"));
    CHECK(!tokens.take(""));
}

static void tokensAreUniqueAndHardToGuess() {
    ActivationTokens a;
    ActivationTokens b;
    std::string first = a.issue();
    CHECK(first != a.issue());
    // Another compositor (or a restart) does not hand out the same strings.
    CHECK(first != b.issue());
    CHECK(first.size() >= 16);
}

static void onlyTheNewestTokensAreKept() {
    ActivationTokens tokens(2);
    std::string oldest = tokens.issue();
    std::string middle = tokens.issue();
    std::string newest = tokens.issue();
    CHECK(!tokens.take(oldest));
    CHECK(tokens.take(middle));
    CHECK(tokens.take(newest));
}

int main() {
    RUN(anIssuedTokenIsTakenOnce);
    RUN(unknownTokensAreRefused);
    RUN(tokensAreUniqueAndHardToGuess);
    RUN(onlyTheNewestTokensAreKept);
    return CHECK_DONE();
}
