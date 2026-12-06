#include "selinux_assembly.hpp"
#include "error.hpp"
#include <map>
#include <regex>
#include <set>
#include <sstream>
namespace voyemu {
namespace {
// Top-level CIL statements; comments outside statements are skipped.
std::vector<std::string> statements(std::string_view text) {
    std::vector<std::string> result;
    std::size_t depth = 0, start = 0;
    bool quoted = false;

    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];

        if (!quoted && depth == 0 && c == ';') {
            const auto end = text.find('\n', i);

            if (end == std::string_view::npos) {
                break;
            }

            i = end;
        } else if (c == '"') {
            quoted = !quoted;
        } else if (!quoted && c == '(') {
            if (depth++ == 0) {
                start = i;
            }
        } else if (!quoted && c == ')') {
            if (depth == 0) {
                throw VoyemuError("SELINUX_ASSEMBLY_SYNTAX", "unbalanced CIL parenthesis");
            }

            if (--depth == 0) {
                result.emplace_back(text.substr(start, i + 1 - start));
            }
        } else if (!quoted && depth == 0 && c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            throw VoyemuError("SELINUX_ASSEMBLY_SYNTAX", "CIL statement required");
        }
    }

    if (depth != 0 || quoted) {
        throw VoyemuError("SELINUX_ASSEMBLY_SYNTAX", "unterminated CIL statement");
    }

    return result;
}

std::vector<std::string> tokens(std::string_view statement) {
    std::vector<std::string> result;
    std::string token;

    for (const char c : statement) {
        if (c == '(' || c == ')' || c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!token.empty()) {
                result.push_back(std::move(token));
                token.clear();
            }
        } else {
            token += c;
        }
    }

    if (!token.empty()) {
        result.push_back(std::move(token));
    }

    return result;
}

std::string normalized(std::string_view statement) {
    std::string result;
    bool space = false;

    for (const char c : statement) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            space = !result.empty();
        } else {
            if (space && c != ')' && result.back() != '(') {
                result += ' ';
            }

            space = false;
            result += c;
        }
    }

    return result;
}

const std::set<std::string> &declaration_kinds() {
    static const std::set<std::string> value = {"type", "typeattribute", "typealias", "attribute"};

    return value;
}

std::set<std::string> declared(const std::vector<std::string_view> &policies) {
    std::set<std::string> names;

    for (const auto policy : policies) {
        for (const auto &statement : statements(policy)) {
            const auto words = tokens(statement);

            if (words.size() > 1 && declaration_kinds().contains(words[0])) {
                names.insert(words[1]);
            }
        }
    }

    return names;
}

const std::regex &generated() {
    static const std::regex value(R"(\bbase_typeattr_(\d+(?:_\d+_0)?)\b)");

    return value;
}

std::string renamed(const std::string &statement) {
    return std::regex_replace(statement, generated(), "odm_base_typeattr_$1");
}

std::set<std::string> generated_names(const std::string &text, std::string_view prefix) {
    std::set<std::string> names;
    const std::regex name("\\b" + std::string(prefix) + R"(base_typeattr_\d+(?:_\d+_0)?\b)");

    for (auto it = std::sregex_iterator(text.begin(), text.end(), name);
         it != std::sregex_iterator(); ++it) {
        names.insert(it->str());
    }

    return names;
}
} // namespace

SelinuxLayer odm_policy_layer(std::string_view additions,
                              const std::vector<std::string_view> &machine_policies,
                              std::string_view generated_definitions) {
    const auto machine_names = declared(machine_policies);
    std::set<std::string> machine_statements, machine_genfscon;

    for (const auto policy : machine_policies) {
        for (const auto &statement : statements(policy)) {
            machine_statements.insert(normalized(statement));
            const auto words = tokens(statement);

            if (words.size() > 2 && words[0] == "genfscon") {
                machine_genfscon.insert(words[1] + " " + words[2]);
            }
        }
    }

    SelinuxLayer result;
    std::vector<std::string> kept;

    for (const auto &statement : statements(additions)) {
        const auto words = tokens(statement);
        const auto &kind = words.front();
        const bool generated_name = statement.find("base_typeattr_") != std::string::npos;
        bool keep = true;

        if (kind == "neverallow" || kind == "neverallowx" || kind == "expandtypeattribute") {
            keep = false;
        } else if (declaration_kinds().contains(kind) && words.size() > 1) {
            keep = !machine_names.contains(words[1]) || words[1].starts_with("base_typeattr_");
        } else if (kind == "roletype" && words.size() > 2) {
            keep = !machine_names.contains(words[2]);
        } else if (kind == "genfscon" && words.size() > 2) {
            keep = !machine_genfscon.contains(words[1] + " " + words[2]);
        }

        if (keep && !generated_name && machine_statements.contains(normalized(statement))) {
            keep = false;
        }

        if (keep) {
            kept.push_back(renamed(statement));
        } else {
            ++result.dropped;
        }
    }

    // Generated attributes the additions use but their public policy defines.
    std::map<std::string, std::string> definitions;

    for (const auto &statement : statements(generated_definitions)) {
        const auto words = tokens(statement);

        if (words.size() > 1 && words[0] == "typeattributeset" &&
            words[1].starts_with("base_typeattr_")) {
            definitions.emplace("odm_" + words[1], renamed(statement));
        }
    }

    std::string text;

    for (const auto &statement : kept) {
        text += statement;
        text += '\n';
    }

    std::set<std::string> defined;

    for (const auto &statement : kept) {
        const auto words = tokens(statement);

        if (words.size() > 1 && words[0] == "typeattribute" &&
            words[1].starts_with("odm_base_typeattr_")) {
            defined.insert(words[1]);
        }
    }

    auto missing = generated_names(text, "odm_");

    while (!missing.empty()) {
        const auto name = *missing.begin();
        missing.erase(missing.begin());

        if (defined.contains(name)) {
            continue;
        }

        const auto found = definitions.find(name);

        if (found == definitions.end()) {
            throw VoyemuError("SELINUX_ASSEMBLY_ATTRIBUTE",
                              "generated attribute without a definition: " + name);
        }

        kept.push_back("(typeattribute " + name + ")");
        kept.push_back(found->second);
        defined.insert(name);

        for (const auto &more : generated_names(found->second, "odm_")) {
            missing.insert(more);
        }
    }

    for (const auto &statement : kept) {
        result.text += statement;
        result.text += '\n';
    }

    result.kept = kept.size();

    return result;
}

SelinuxLayer odm_contexts_layer(SelinuxContexts kind, std::string_view emulator,
                                const std::vector<std::string_view> &machine_contexts,
                                const std::vector<std::string_view> &policies) {
    const auto names = declared(policies);
    const auto entries = [&](std::string_view text) {
        std::vector<std::tuple<std::string, std::vector<std::string>, std::string>> result;
        std::istringstream in{std::string(text)};

        for (std::string line; std::getline(in, line);) {
            std::istringstream words{line};
            std::vector<std::string> fields;

            for (std::string field; words >> field;) {
                fields.push_back(field);
            }

            if (fields.empty() || fields.front().starts_with('#')) {
                continue;
            }

            std::string key;
            std::vector<std::string> types;

            for (const auto &field : fields) {
                if (kind == SelinuxContexts::seapp) {
                    if (field.starts_with("domain=") || field.starts_with("type=")) {
                        types.push_back(field.substr(field.find('=') + 1));
                    } else if (!field.starts_with("levelFrom=") && !field.starts_with("level=")) {
                        key += (key.empty() ? "" : " ") + field;
                    }
                } else if (field.starts_with("u:object_r:")) {
                    const auto end = field.find(':', 11);
                    types.push_back(field.substr(11, end == std::string::npos ? end : end - 11));
                }
            }

            if (kind != SelinuxContexts::seapp) {
                key = fields.front();

                if (kind == SelinuxContexts::file && fields.size() == 3) {
                    key += " " + fields[1];
                }
            }

            result.emplace_back(key, types, line);
        }

        return result;
    };
    std::set<std::string> machine_keys;

    for (const auto text : machine_contexts) {
        for (const auto &[key, types, line] : entries(text)) {
            machine_keys.insert(key);
        }
    }

    SelinuxLayer result;

    for (const auto &[key, types, line] : entries(emulator)) {
        bool keep = !machine_keys.contains(key);

        for (const auto &type : types) {
            keep = keep && names.contains(type);
        }

        if (keep) {
            result.text += line;
            result.text += '\n';
            ++result.kept;
        } else {
            ++result.dropped;
        }
    }

    return result;
}

std::string machine_contexts_without(SelinuxContexts kind, std::string_view machine,
                                     const std::vector<std::string> &excluded_keys) {
    std::map<std::string, std::size_t> excluded;

    for (const auto &key : excluded_keys) {
        excluded.emplace(key, 0);
    }

    std::string result;
    std::istringstream in{std::string(machine)};

    for (std::string line; std::getline(in, line);) {
        std::istringstream words{line};
        std::vector<std::string> fields;

        for (std::string field; words >> field;) {
            fields.push_back(field);
        }

        if (!fields.empty() && !fields.front().starts_with('#') && kind != SelinuxContexts::seapp) {
            auto key = fields.front();

            if (kind == SelinuxContexts::file && fields.size() == 3) {
                key += " " + fields[1];
            }

            if (const auto found = excluded.find(key); found != excluded.end()) {
                ++found->second;
                continue;
            }
        }

        result += line;
        result += '\n';
    }

    for (const auto &[key, count] : excluded) {
        if (count == 0) {
            throw VoyemuError("SELINUX_ASSEMBLY_EXCLUSION",
                              "machine contexts exclusion matches no entry: " + key);
        }
    }

    return result;
}

std::string file_context_directory_label(std::string_view contexts, std::string_view path) {
    std::string exact, matched;
    std::istringstream in{std::string(contexts)};

    for (std::string line; std::getline(in, line);) {
        std::istringstream words{line};
        std::vector<std::string> fields;

        for (std::string field; words >> field;) {
            fields.push_back(field);
        }

        if (fields.empty() || fields.front().starts_with('#') ||
            (fields.size() == 3 && fields[1] != "-d") || fields.size() > 3 || fields.size() < 2) {
            continue;
        }

        const auto &spec = fields.front();

        if (spec.find_first_of(".^$?*+|[({\\") == std::string::npos) {
            if (spec == path) {
                exact = fields.back();
            }
        } else if (std::regex_match(std::string(path), std::regex(spec))) {
            matched = fields.back();
        }
    }

    const auto &label = exact.empty() ? matched : exact;

    if (label.empty()) {
        throw VoyemuError("SELINUX_ASSEMBLY_LABEL", "no file context labels " + std::string(path));
    }

    return label;
}
} // namespace voyemu
