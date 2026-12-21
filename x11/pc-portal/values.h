// pc-portal's plain logic: no bus, no bridge.
#pragma once

#include <string>
#include <vector>

namespace pcportal {

// The desktop file id of the bundle's "Android" entry (share/applications/capivaos-android.desktop): it
// hands links and files to Android through xdg-open.
constexpr char kAndroidAppId[] = "capivaos-android";

struct Rgb {
    double r, g, b;
};

// "#rrggbb" as the Settings portal's accent-color, each part from 0 to 1.
bool parseAccent(const std::string& hex, Rgb& out);

// A JSON array of strings, as Android sends paths ("[\"/home/u/a\"]"); empty when it is not one.
std::vector<std::string> parseStringList(const std::string& json);

// The other way: a JSON array of strings, for a line to Android.
std::string writeStringList(const std::vector<std::string>& values);

// file:// URI of an absolute path, every byte but unreserved ones and '/' escaped.
std::string fileUriOf(const std::string& path);

// The Settings portal's namespace filter: none or "" takes all, "a.b.*" takes a prefix, else exact names.
bool isNamespaceWanted(const std::vector<std::string>& wanted, const std::string& space);

// The AppChooser answer without a dialog: Android's entry when offered (or nothing is), else the first.
std::string chooseApplication(const std::vector<std::string>& choices);

}  // namespace pcportal
