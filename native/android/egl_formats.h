// The dmabuf formats and modifiers this GPU's EGL can import (EGL_EXT_image_dma_buf_import_modifiers).
#pragma once

#include <vector>

#include "core/formats.h"

namespace pcwl {

std::vector<FormatModifier> queryEglFormats();

}  // namespace pcwl
