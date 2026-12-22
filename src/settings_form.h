#pragma once
// The settings window's portable side: which .env settings it shows, reading
// them out of a Config, and writing changes back into the .env text without
// touching anything else in the file (comments, the SDK key and secret, ...).
#include "config.h"
#include <map>
#include <string>
#include <utility>
#include <vector>

enum class FieldKind { Text, Password, Number, Choice, Check, File };

struct FieldChoice {
    const char *value;   // as written to .env
    const char *label;   // as shown in the window
};

struct FieldDef {
    const char *key;     // .env key
    const char *label;
    FieldKind kind;
    int group;           // index into settings_groups()
    const char *hint;    // tooltip
    std::vector<FieldChoice> choices;   // FieldKind::Choice
};

const std::vector<const char *> &settings_groups();
const std::vector<FieldDef> &settings_fields();

// Current value of every field (by key), as .env text ("true"/"false" for checks).
std::map<std::string, std::string> config_values(const Config &cfg);

// Rewrite .env text so each key in `values` gets its value: lines that set the
// key are updated in place (keeping their comments); keys that aren't in the
// file are added at the end, but only if they would otherwise not come out as
// wanted (so defaults don't clutter the file). Keeps the BOM and line endings.
std::string update_env_text(const std::string &text, const std::map<std::string, std::string> &values);

// A value as it must be written after KEY= so parse_env() reads it back as-is.
std::string env_value_text(const std::string &value);

// "@@key<TAB>code<TAB>text" (see logx::status). False for ordinary log lines.
bool parse_status_line(const std::string &line, std::string &key, std::string &code, std::string &text);
