#include "kit.hpp"

#include "app_home.hpp"
#include "auto_profile.hpp"

#include "app_paths.hpp"

#include <cstdlib>
#include <sstream>

namespace portablekit::app {
namespace {

namespace fs = std::filesystem;

std::string replaced(std::string text, const std::string &name, const std::string &value) {
    const std::string mark = "{" + name + "}";
    for (std::size_t at = 0; (at = text.find(mark, at)) != std::string::npos; at += value.size())
        text.replace(at, mark.size(), value);
    return text;
}

// The compilers a kit starts read these ("env.NAME" in kit.txt).
void set_environment(const Kit &kit) {
    for (const auto &[key, value] : kit.values) {
        if (!key.starts_with("env.")) continue;
        const std::string name = key.substr(4), text = replaced(value, "kit", kit.folder.generic_string());
#if defined(_WIN32)
        _putenv_s(name.c_str(), text.c_str());
#else
        setenv(name.c_str(), text.c_str(), 1);
#endif
    }
}

const Kit *&active() {
    static const Kit *kit = nullptr;
    return kit;
}

} // namespace

std::string Kit::text(const std::string &key, const std::string &fallback) const {
    const auto it = values.find(key);
    return it != values.end() ? it->second : fallback;
}

std::vector<std::string> Kit::words(const std::string &key,
                                    const std::vector<std::pair<std::string, std::string>> &names) const {
    std::vector<std::string> result;
    std::istringstream in(text(key));
    for (std::string word; in >> word;) {
        word = replaced(std::move(word), "kit", path_text(folder));
        for (const auto &[name, value] : names) word = replaced(std::move(word), name, value);
        result.push_back(std::move(word));
    }
    return result;
}

const std::vector<Kit> &kits() {
    static const std::vector<Kit> found = [] {
        std::vector<Kit> list;
        std::error_code ec;
        for (const auto &entry : fs::directory_iterator(portablekit::executable_directory() / "kits", ec)) {
            Kit kit;
            kit.values = read_key_values(entry.path() / "kit.txt");
            if (kit.values.empty()) continue;
            kit.id = path_text(entry.path().filename());
            kit.name = kit.text("name", kit.id);
            kit.folder = entry.path();
            list.push_back(std::move(kit));
        }
        return list;
    }();
    return found;
}

bool builds_for_this_computer() {
#if defined(_WIN32)
    if (kits().empty()) return true;
    std::error_code ec;
    return fs::exists(portablekit::executable_directory() / "toolchain", ec);
#else
    return true;
#endif
}

const Kit *active_kit() {
    static const bool chosen = [] {
        if (edition_profile() != nullptr && !kits().empty() && !builds_for_this_computer())
            (void)set_active_kit(kits().front().id);
        return true;
    }();
    (void)chosen;
    return active();
}

bool set_active_kit(const std::string &id) {
    if (id == "pc") {
        active() = nullptr;
        return true;
    }
    for (const Kit &kit : kits()) {
        if (kit.id != id) continue;
        active() = &kit;
        set_environment(kit);
        return true;
    }
    return false;
}

std::string version_name() {
    const Kit *kit = active_kit();
    return (kit != nullptr ? kit->text("short", kit->name) : std::string("PC")) + " version";
}

} // namespace portablekit::app
