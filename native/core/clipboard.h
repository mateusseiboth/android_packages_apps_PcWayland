// What the clipboard carries between Android and the Linux apps, and which MIME types stand for it.
// Plain text and PNG images only; everything else a Linux app offers is left out.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pcwl {

// The codes are shared with NativeCompositor.kt (ClipKind).
enum class ClipKind : int32_t { Text = 0, Image = 1 };

struct ClipFormat {
    const char* mime;
    ClipKind kind;
};

// What a Linux app's selection is read as, best first (text before image: copying a picture in a
// browser offers no text, copying text never offers a picture).
const std::vector<ClipFormat>& readableFormats();

// What Android's clip is offered as to the Linux apps.
const std::vector<const char*>& offeredMimes(ClipKind kind);

// The first readable format the source offers, if any.
std::optional<ClipFormat> pickReadableFormat(const std::vector<std::string>& offered);

// Android's binder carries the text (as UTF-16), images travel by a file: the limits differ.
size_t maxClipBytes(ClipKind kind);

}  // namespace pcwl
