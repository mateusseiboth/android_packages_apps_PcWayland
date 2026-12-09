// The icon a tray item shows. The files come from icon_files.cc.
#include "tray.h"

namespace pctray {

Icon resolveIcon(const Item& item) {
    bool wantsAttention = item.status == kStatusNeedsAttention;
    const std::string& name =
        wantsAttention && !item.attentionIconName.empty() ? item.attentionIconName : item.iconName;
    const Icon& pixmap =
        wantsAttention && item.attentionPixmap.format != kIconNone ? item.attentionPixmap : item.pixmap;
    if (!name.empty()) {
        std::string path = findIconFile(name, item.iconThemePath);
        if (!path.empty()) {
            Icon icon = readIconFile(path);
            if (icon.format != kIconNone) return icon;
        }
    }
    return pixmap;
}

}  // namespace pctray
