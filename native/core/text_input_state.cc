#include "core/text_input_state.h"

#include <algorithm>
#include <set>

namespace pcwl {

bool TextInputFields::canSubmit() const {
    return std::find(actions.begin(), actions.end(), kTextInputActionSubmit) != actions.end();
}

// Enable and disable both start over: what the last enable set is gone.
void TextInputState::enable() {
    pending_ = TextInputFields{.isEnabled = true};
    hasEnable_ = true;
}

void TextInputState::disable() {
    pending_ = TextInputFields{};
    hasEnable_ = false;
}

void TextInputState::setSurroundingText(std::string text, int32_t cursor, int32_t anchor) {
    pending_.surrounding = SurroundingText{std::move(text), cursor, anchor};
}

void TextInputState::setTextChangeCause(uint32_t cause) { pending_.changeCause = cause; }

void TextInputState::setContentType(uint32_t hint, uint32_t purpose) {
    pending_.hint = hint;
    pending_.purpose = purpose;
}

void TextInputState::setCursorRectangle(Rect rectangle) { pending_.cursorRectangle = rectangle; }

bool TextInputState::setAvailableActions(const std::vector<uint32_t>& actions) {
    std::set<uint32_t> unique(actions.begin(), actions.end());
    if (unique.size() != actions.size() || unique.count(0)) return false;
    pending_.actions = actions;
    return true;
}

bool TextInputState::commit() {
    serial_++;
    isNewField_ = hasEnable_;
    hasEnable_ = false;
    bool isChanged = !(pending_ == current_) || pending_.changeCause != 0 || isNewField_;
    current_ = pending_;
    pending_.changeCause = 0;
    return isChanged;
}

void TextInputState::reset() {
    hasEnable_ = false;
    isNewField_ = false;
    pending_ = TextInputFields{};
    current_ = TextInputFields{};
}

}  // namespace pcwl
