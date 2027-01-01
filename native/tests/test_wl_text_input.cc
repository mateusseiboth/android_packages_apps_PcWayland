// Android's keyboard typing into a Linux app's zwp_text_input_v3 field (#794): deletions reach the app as its own
// Backspace and Delete keys, and what the keyboard does after them waits until the app has read them. GTK applies a
// text-input done at once but queues the keys, so a commit sent with them would land before the deletion.
#include <poll.h>

#include <algorithm>
#include <string>
#include <vector>

#include "tests/check.hh"
#include "tests/harness.hh"
#include "text-input-unstable-v3-client-protocol.h"
#include "wl/seat.h"
#include "wl/text_input.h"

using namespace test;

namespace {

constexpr uint32_t kBackspace = 14;
constexpr uint32_t kDelete = 111;

struct Extra {
    zwp_text_input_manager_v3* textInputs = nullptr;
};

void onExtraGlobal(void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t) {
    if (std::string(interface) != zwp_text_input_manager_v3_interface.name) return;
    static_cast<Extra*>(data)->textInputs = static_cast<zwp_text_input_manager_v3*>(
            wl_registry_bind(registry, name, &zwp_text_input_manager_v3_interface, 1));
}
void onExtraGlobalRemove(void*, wl_registry*, uint32_t) {}
const wl_registry_listener kExtraRegistry = {onExtraGlobal, onExtraGlobalRemove};

// The text input's events go to the same log as the keyboard's, so their order shows.
std::vector<std::string>& logOf(void* d) { return *static_cast<std::vector<std::string>*>(d); }
void tiEnter(void*, zwp_text_input_v3*, wl_surface*) {}
void tiLeave(void*, zwp_text_input_v3*, wl_surface*) {}
void tiPreedit(void* d, zwp_text_input_v3*, const char* text, int32_t, int32_t) {
    logOf(d).push_back(std::string("preedit ") + (text ? text : ""));
}
void tiCommit(void* d, zwp_text_input_v3*, const char* text) {
    logOf(d).push_back(std::string("commit ") + (text ? text : ""));
}
void tiDelete(void* d, zwp_text_input_v3*, uint32_t before, uint32_t after) {
    logOf(d).push_back("delete " + std::to_string(before) + " " + std::to_string(after));
}
void tiDone(void* d, zwp_text_input_v3*, uint32_t) { logOf(d).push_back("done"); }
void tiAction(void*, zwp_text_input_v3*, uint32_t, uint32_t) {}
void tiLanguage(void*, zwp_text_input_v3*, const char*) {}
void tiPreeditHint(void*, zwp_text_input_v3*, uint32_t, uint32_t, uint32_t) {}
const zwp_text_input_v3_listener kTextInput = {tiEnter, tiLeave, tiPreedit, tiCommit, tiDelete,
                                               tiDone,  tiAction, tiLanguage, tiPreeditHint};

struct Fixture {
    FakeScene scene;
    pcwl::Server server;
    TestClient app;
    ClientWindow* window = nullptr;
    pcwl::WindowId id = 0;
    Extra extra;
    zwp_text_input_v3* textInput = nullptr;

    Fixture() : server(scene, pcwl::ServerConfig{}), app(server) {
        app.keyboard();
        window = app.createToplevel();
        app.show(window, 400, 300);
        id = lastWindow(scene);
        server.attachWindow(id, 800, 600);
        wl_registry* registry = wl_display_get_registry(app.display);
        wl_registry_add_listener(registry, &kExtraRegistry, &extra);
        app.roundtrip();
        textInput = zwp_text_input_manager_v3_get_text_input(extra.textInputs, app.seat);
        zwp_text_input_v3_add_listener(textInput, &kTextInput, &app.events.log);
        server.setWindowFocus(id, true);
        app.roundtrip();
        zwp_text_input_v3_enable(textInput);
        zwp_text_input_v3_set_surrounding_text(textInput, "teh", 3, 3);
        zwp_text_input_v3_commit(textInput);
        app.roundtrip();
        app.events.log.clear();
    }

    void send(const pcwl::ImeEdit& edit) { server.seat().textInput().sendEdit(id, edit); }

    // The app reads what the compositor sent, but nothing it answers reaches the compositor yet.
    void readOnly() {
        server.dispatch(0);
        while (wl_display_prepare_read(app.display) != 0) wl_display_dispatch_pending(app.display);
        pollfd pfd{wl_display_get_fd(app.display), POLLIN, 0};
        if (poll(&pfd, 1, 0) > 0) {
            wl_display_read_events(app.display);
        } else {
            wl_display_cancel_read(app.display);
        }
        wl_display_dispatch_pending(app.display);
    }

    std::vector<std::string> log() const { return app.events.log; }
};

std::string keyOf(uint32_t code, bool isPressed) { return "key " + std::to_string(code) + (isPressed ? " 1" : " 0"); }

bool has(const std::vector<std::string>& log, const std::string& event) {
    return std::find(log.begin(), log.end(), event) != log.end();
}

// Where [event] is in the log (first or last time), -1 when it is not.
long indexOf(const std::vector<std::string>& log, const std::string& event) {
    auto it = std::find(log.begin(), log.end(), event);
    return it == log.end() ? -1 : long(it - log.begin());
}

long lastIndexOf(const std::vector<std::string>& log, const std::string& event) {
    auto it = std::find(log.rbegin(), log.rend(), event);
    return it == log.rend() ? -1 : long(log.rend() - it) - 1;
}

}  // namespace

static void aDeletionIsTheAppsOwnBackspaceAndDeleteKeys() {
    Fixture f;
    pcwl::ImeEdit edit;
    edit.keysBefore = 2;
    edit.keysAfter = 1;
    f.send(edit);
    f.app.roundtrip();
    std::vector<std::string> expected = {keyOf(kBackspace, true), keyOf(kBackspace, false), keyOf(kBackspace, true),
                                         keyOf(kBackspace, false), keyOf(kDelete, true),    keyOf(kDelete, false)};
    CHECK(f.log() == expected);
    CHECK(!has(f.log(), "delete 2 1"));
}

static void theCommitAfterADeletionWaitsUntilTheAppHasReadTheKeys() {
    Fixture f;
    pcwl::ImeEdit edit;
    edit.keysBefore = 3;
    edit.commit = "the";
    f.send(edit);
    f.readOnly();
    CHECK(has(f.log(), keyOf(kBackspace, false)));
    CHECK(!has(f.log(), "commit the"));
    f.app.roundtrip();
    std::vector<std::string> log = f.log();
    CHECK(lastIndexOf(log, keyOf(kBackspace, false)) >= 0);
    CHECK(indexOf(log, "commit the") > lastIndexOf(log, keyOf(kBackspace, false)));
    CHECK_EQ(std::count(log.begin(), log.end(), keyOf(kBackspace, true)), long(3));
}

static void laterEditsWaitBehindTheDeletionInOrder() {
    Fixture f;
    pcwl::ImeEdit deletion;
    deletion.keysBefore = 1;
    f.send(deletion);
    pcwl::ImeEdit first;
    first.commit = "a";
    f.send(first);
    pcwl::ImeEdit second;
    second.commit = "b";
    f.send(second);
    f.readOnly();
    CHECK(!has(f.log(), "commit a"));
    f.app.roundtrip();
    std::vector<std::string> log = f.log();
    CHECK(indexOf(log, keyOf(kBackspace, false)) >= 0);
    CHECK(indexOf(log, "commit a") > indexOf(log, keyOf(kBackspace, false)));
    CHECK(indexOf(log, "commit b") > indexOf(log, "commit a"));
}

static void aPreeditGoesBeforeTheKeysAndComesBackAfter() {
    Fixture f;
    pcwl::ImeEdit composing;
    composing.preedit = pcwl::Preedit{"ab", 2, 2};
    f.send(composing);
    f.app.roundtrip();
    f.app.events.log.clear();
    pcwl::ImeEdit deletion;
    deletion.keysBefore = 1;
    deletion.preedit = pcwl::Preedit{"ab", 2, 2};
    f.send(deletion);
    f.app.roundtrip();
    std::vector<std::string> expected = {"done", keyOf(kBackspace, true), keyOf(kBackspace, false), "preedit ab",
                                         "done"};
    CHECK(f.log() == expected);
}

static void aBackspaceHeldOnTheKeyboardIsNotPressedAgain() {
    Fixture f;
    f.server.seat().key(f.id, kBackspace, true, 1);
    f.app.roundtrip();
    pcwl::ImeEdit deletion;
    deletion.keysBefore = 1;
    f.send(deletion);
    f.app.roundtrip();
    std::vector<std::string> log = f.log();
    CHECK_EQ(std::count(log.begin(), log.end(), keyOf(kBackspace, true)), long(1));
    CHECK(!has(log, keyOf(kBackspace, false)));
}

static void editsWaitingWhenTheFieldLosesTheFocusAreDropped() {
    Fixture f;
    pcwl::ImeEdit deletion;
    deletion.keysBefore = 1;
    deletion.commit = "x";
    f.send(deletion);
    f.readOnly();
    f.server.setWindowFocus(f.id, false);
    f.app.roundtrip();
    CHECK(!has(f.log(), "commit x"));
}

int main() {
    RUN(aDeletionIsTheAppsOwnBackspaceAndDeleteKeys);
    RUN(theCommitAfterADeletionWaitsUntilTheAppHasReadTheKeys);
    RUN(laterEditsWaitBehindTheDeletionInOrder);
    RUN(aPreeditGoesBeforeTheKeysAndComesBackAfter);
    RUN(aBackspaceHeldOnTheKeyboardIsNotPressedAgain);
    RUN(editsWaitingWhenTheFieldLosesTheFocusAreDropped);
    return CHECK_DONE();
}
