#include "qnx_guest_shell.hpp"
#include "os/platform.hpp"
#include "process.hpp"
#include "qnx_imagefs.hpp"
#include "qnx_passion_platform.hpp"
#include "qnx_prepare.hpp"
#include "qnx_qinggan11.hpp"
#include "scratch_directory.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace voyemu;
namespace {
void need(bool yes, const std::string &message) {
    if (!yes) {
        throw std::runtime_error(message);
    }
}

std::string read(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);

    need(bool(input), "cannot read " + path.string());

    return {std::istreambuf_iterator<char>(input), {}};
}

void refuses(std::string_view script, std::string_view code) {
    try {
        (void)prepare_qnx_guest_shell(script);
    } catch (const std::runtime_error &error) {
        need(std::string_view(error.what()).starts_with(code),
             "expected " + std::string(code) + ", got " + error.what());

        return;
    }

    throw std::runtime_error("accepted " + std::string(script));
}

void minifies(std::string_view script, std::string_view expected) {
    const auto actual = prepare_qnx_guest_shell(script);

    need(actual == expected, "minified\n" + std::string(script) + "into\n" + actual);
    need(prepare_qnx_guest_shell(actual) == actual, "not idempotent\n" + actual);
}

std::vector<std::filesystem::path> host_shells() {
    std::vector<std::filesystem::path> shells{"/bin/sh"};

    if (std::filesystem::exists("/bin/bash")) {
        shells.emplace_back("/bin/bash");
    }

    return shells;
}

ProcessResult shell(const std::filesystem::path &executable, std::vector<std::string> arguments) {
    ProcessSpec spec;

    spec.executable = executable;
    spec.arguments = std::move(arguments);
    spec.directory = std::filesystem::current_path();

    return execute(spec, 10000, 64 * 1024);
}

// bash 5.2 and newer print the script they parsed, with a blank line where the source had blank or
// comment lines between commands: apart from those, minification must leave it unchanged. Other
// hosts skip this comparison.
void same_parse(const std::string &original, const std::string &installed,
                const std::string &label) {
    // The host shells are POSIX ones.
    if (voyemu::os::host_windows) {
        return;
    }

    if (!std::filesystem::exists("/bin/bash")) {
        return;
    }

    const ScratchDirectory scratch("voyemu-guest-shell");
    const auto &directory = scratch.path();
    auto parse = [&](const std::string &script) {
        std::ofstream(directory / "script.sh", std::ios::binary) << script;
        auto result = shell("/bin/bash", {"--pretty-print", (directory / "script.sh").string()});
        std::string lines;

        for (std::size_t at = 0; at < result.output.size();) {
            const auto end = std::min(result.output.find('\n', at), result.output.size());
            const auto line = std::string_view(result.output).substr(at, end - at);

            if (line.find_first_not_of(" \t") != std::string_view::npos) {
                lines.append(line).append("\n");
            }

            at = end + 1;
        }

        result.output = lines;

        return result;
    };
    const auto probe = parse("echo probe\n");

    if (probe.exit_code != 0 || probe.output.find("echo probe") == std::string::npos) {
        return;
    }

    const auto before = parse(original), after = parse(installed);
    need(before.exit_code == 0 && after.exit_code == 0 && !before.output.empty() &&
                 after.output == before.output,
         label + " parses differently after minification");
}

// The largest ssplash the writer accepts: in place for A11, into zero padding for A9 and Passion.
std::size_t ssplash_slot(const std::string &display, bool zero_padding) {
    const auto original = read_qnx_imagefs_file(display, "bin/ssplash");
    std::size_t low = original.size(), high = original.size() + 4096;

    while (zero_padding && low < high) {
        const auto middle = (low + high + 1) / 2;

        try {
            (void)replace_qnx_imagefs_file_in_zero_padding(
                    display, "bin/ssplash", sha256_bytes(original), std::string(middle, 'x'), 4096);
            low = middle;
        } catch (const std::runtime_error &) {
            high = middle - 1;
        }
    }

    return low;
}
} // namespace

int main() try {
    // Comments, indentation and blank lines go; quoted text, expansions and line breaks stay.
    minifies("#!/bin/sh\n# comment\n\n    echo a   # trailing\n\techo b\t\n",
             "#!/bin/sh\necho a\necho b\n");
    minifies("echo \"a # b\" 'c # d' e#f $# ${#x} ${x#*/} ${x##*/}\n",
             "echo \"a # b\" 'c # d' e#f $# ${#x} ${x#*/} ${x##*/}\n");
    minifies("echo a\\ #b \\# c # d\n", "echo a\\ #b \\# c\n");
    minifies("echo \"${x:-a #b}\" ${y:-'c #d'} \"$(echo \"e # f\")\" `echo g`#h\n",
             "echo \"${x:-a #b}\" ${y:-'c #d'} \"$(echo \"e # f\")\" `echo g`#h\n");
    minifies("x='one\n    # two\n'  # three\ny=\"four\n  five\" # six\n",
             "x='one\n    # two\n'\ny=\"four\n  five\"\n");
    minifies("case $x in\n    *'#'*) echo hash ;; # pattern\n    a|b) ;;\nesac\n",
             "case $x in\n*'#'*) echo hash ;;\na|b) ;;\nesac\n");
    minifies("f() {\n    # body\n    echo \"$1\" \\\n        two\\\n  three\n}\n",
             "f() {\necho \"$1\" \\\n two\\\n three\n}\n");
    minifies("echo a \\\n# joined comment\necho b\n", "echo a \\\n\necho b\n");
    minifies("echo a\\\n#b\n", "echo a\\\n#b\n");
    minifies("echo \"$( (echo x) )\" $((1 + 2))\n", "echo \"$( (echo x) )\" $((1 + 2))\n");
    minifies("echo 'it''s' \"q\\\"#\" x\\\\ #y\n", "echo 'it''s' \"q\\\"#\" x\\\\\n");
    refuses("cat <<EOF\n# data\nEOF\n", "QNX_GUEST_SHELL_HEREDOC: line 1 ");
    refuses("echo\ncat <<-'EOF'\nEOF\n", "QNX_GUEST_SHELL_HEREDOC: line 2 ");
    refuses("echo $'a\\'b'\n", "QNX_GUEST_SHELL_QUOTING: line 1 ");
    refuses("x=$(echo a # b\n)\n", "QNX_GUEST_SHELL_COMMENT: line 1 ");
    refuses("x=`echo a # b`\n", "QNX_GUEST_SHELL_COMMENT: line 1 ");
    refuses("echo 'open\n", "QNX_GUEST_SHELL_UNTERMINATED");
    refuses("echo \"${x\n", "QNX_GUEST_SHELL_UNTERMINATED");
    refuses("echo $(true\n", "QNX_GUEST_SHELL_UNTERMINATED");
    refuses("echo \\\n", "QNX_GUEST_SHELL_UNTERMINATED");
    refuses("echo a", "QNX_GUEST_SHELL_SOURCE");
    refuses(std::string("echo \0\n", 7), "QNX_GUEST_SHELL_SOURCE");

    // The host shells are POSIX ones.
    if (!voyemu::os::host_windows) {
        // The minified script prints exactly what the original prints.
        const std::string semantics = R"SH(#!/bin/sh
# leading comment
set -- one 'two # words' three   # trailing comment
echo "count $# ${#1}" a#b # comment
v=path/to/file.tar.gz
echo ${v#*/} ${v##*/} ${v%.*} "${v%%.*}" "${unset_value:-default # word}"
echo a\ #not-comment escaped\#hash \# done
    echo "indented"	# tab comment
case "$2" in
    *'#'*) echo hash-in-pattern ;;   # comment after a pattern
    *) echo none ;;
esac
show() {
    # comment in a function
    echo "in show: $1"
}
show "arg # one"
y=$(echo "sub # quoted"; echo sub2)   # comment
echo "$y" "$( (echo nested) )" $(( 2 + 3 ))
z=`echo back`#tail
echo "$z"
multi='line one
    # indented line in quotes

line four'
echo "$multi"
dq="first
  second # still quoted"
echo "$dq"
echo long \
    continued \
line
echo joined\
    word
echo comment after \
# a joined comment
echo end
)SH";
        const auto compact = prepare_qnx_guest_shell(semantics);
        need(compact.size() < semantics.size() && compact.find("# leading") == std::string::npos,
             "semantic fixture did not shrink");
        same_parse(semantics, compact, "semantic fixture");

        for (const auto &executable : host_shells()) {
            const auto before = shell(executable, {"-c", semantics}),
                       after = shell(executable, {"-c", compact});
            need(before.exit_code == 0 && !before.timed_out &&
                         after.exit_code == before.exit_code && after.output == before.output &&
                         before.output.find("end") != std::string::npos,
                 executable.string() + " output changed:\n" + before.output + "---\n" +
                         after.output);
        }
    }

    const auto root =
            std::filesystem::path(__FILE__).parent_path().parent_path().parent_path().parent_path();
    const auto guest = root / "src/guest/qnx";
    unsigned scripts = 0;

    // Every shipped guest script minifies, stays idempotent and parses as before.
    for (const auto &item : std::filesystem::directory_iterator(guest)) {
        const auto name = item.path().filename().string();

        if (item.path().extension() != ".sh" || name.ends_with(".test.sh")) {
            continue;
        }

        const auto source = read(item.path()), installed = prepare_qnx_guest_shell(source);
        need(prepare_qnx_guest_shell(installed) == installed && installed.size() <= source.size(),
             name + " minification");

        // The host shells are POSIX ones.
        if (!voyemu::os::host_windows) {
            for (const auto &executable : host_shells()) {
                const auto result = shell(executable, {"-n", "-c", installed});
                need(result.exit_code == 0, name + " fails " + executable.string() +
                                                    " -n after minification: " + result.output);
            }
        }

        same_parse(source, installed, name);
        std::cout << name << ": " << source.size() << " -> " << installed.size() << " bytes\n";
        ++scripts;
    }

    need(scripts >= 4, "shipped guest scripts missing");
    // The installed runtime of each adapter fits its OEM bin/ssplash slot, which preparation does
    // not grow: in place on A11, into the zero padding that follows it on A9 and Passion.
    const auto runtime = read(guest / "qnx-runtime.sh");
    const auto qinggan09 = qnx_qinggan09_runtime(runtime, read(guest / "persistent-runtime.sh"),
                                                 true),
               qinggan11 = qnx_kanzi_gauge_runtime(prepare_qnx_qinggan11_startup(
                       prepare_qnx_qinggan11_runtime(qnx_native_mcu_async_runtime(runtime),
                                                     std::string(64, '0')),
                       read(guest / "persistent-runtime.sh")));
    const auto installed09 = prepare_qnx_guest_shell(qinggan09);

    if (!os::host_windows) {
        const auto start = installed09.find("qm_wait_ram_driver() {"),
                   end = installed09.find("qm_wait_oem_mount() {", start);
        need(start < end && end != installed09.npos, "RAM driver wait");
        auto wait = installed09.substr(start, end - start);
        constexpr std::string_view driver = "/proc/boot/bin/devb-ram", delay = "/bin/sleep 0.1";
        wait.replace(wait.find(driver), driver.size(), "/bin/sh");
        wait.replace(wait.find(delay), delay.size(), "advance");
        wait += R"SH(
advance() { polls=$((polls+1)); }
kill() { [ "$1" = -0 ] && [ "$2" = 473 ] && [ "$polls" -lt "$busy" ]; }
polls=0; busy=3
qm_wait_ram_driver 473 && [ "$polls" = 3 ] || exit 1
polls=0; busy=200
if qm_wait_ram_driver 473; then exit 2; fi
[ "$polls" = 160 ] || exit 3
polls=0
qm_wait_ram_driver 1 && [ "$polls" = 0 ] || exit 4
if qm_wait_ram_driver ''; then exit 5; fi
if qm_wait_ram_driver 0; then exit 6; fi
)SH";

        const auto pid = installed09.find("qm_pid_matches() {"),
                   owner = installed09.find("qm_owner_pid() {", pid);
        need(pid < owner && owner != installed09.npos, "A9 PID and readiness checks");
        auto ready = installed09.substr(pid, owner - pid);
        ready.replace(ready.find("/bin/grep"), std::string_view("/bin/grep").size(), "grep");
        const ScratchDirectory scratch("voyemu-hmi-wait");
        // Run the installed function as a background command, just as qm_bounded does.
        // Observe its own timer via the trap, including when the watchdog sends TERM.
        ready += R"SH(
cd "$1" || exit 10
wait() { command wait "$1"; rc=$?; echo "$1" >collected; return "$rc"; }
check() {
    : >collected
    qm_ready_child "$$" "$2" "${3-console}" pid file &
    waiter=$!
    if [ "${4-}" = cancel ]; then
        /bin/sleep .2
        kill -TERM "$waiter" || return 1
    fi
    command wait "$waiter"; rc=$?
    read timer <collected && [ "$rc" = "$1" ] && ! kill -0 "$timer" 2>/dev/null
}
printf %s "$$" >file
: >console
check 0 3 || exit 11
echo FATAL: >console
check 1 3 || exit 12
check 1 3 missing || exit 13
: >console
echo "$$" >file
check 1 1 || exit 14
check 1 3 console cancel || exit 15
)SH";

        for (const auto &executable : host_shells()) {
            need(shell(executable, {"-c", wait}).exit_code == 0,
                 "driver readiness alone cannot publish the A9 root under a live startupmgr");
            const auto result = shell(executable, {"-c", ready, "hmi", scratch.path().string()});
            need(result.exit_code == 0,
                 "HMI checks and timer collection, case " + std::to_string(result.exit_code));
        }
    }

    need(installed09.find("qm_wait_ram_driver \"${PPID-}\" || exit 1") != installed09.npos &&
                 installed09.find("qm_bounded themmgr-ready ") <
                         installed09.find("/usr/bin/hmimgr >") &&
                 installed09.find("qm_bounded hmi-ready qm_ready_child ") != installed09.npos &&
                 qinggan11.find("qm_wait_ram_driver \"${PPID-}\"") == qinggan11.npos,
         "A9 manager handoff, theme and HMI order");
    same_parse(qinggan09, installed09, "A9 runtime");
    same_parse(qinggan11, prepare_qnx_guest_shell(qinggan11), "A11 runtime");
    struct Install {
        std::string profile, bytes;
        std::size_t slot;
        bool zero_padding;
    };
    // Every profile with a QNX installs the runtime of its hardware adapter; both qinggan11
    // adapters install the same runtime.
    std::vector<Install> installs;

    for (const auto &entry : std::filesystem::directory_iterator(root / "profiles")) {
        const auto definition = entry.path() / "profile-qnx.json";

        if (!std::filesystem::is_regular_file(definition)) {
            continue;
        }

        const auto adapter =
                read_private_json(definition, 128 * 1024).value("hardware_adapter", std::string{});
        const auto profile = entry.path().filename().string();

        // A draft that only pins the QNX originals installs no runtime.
        if (adapter.empty()) {
            continue;
        }

        if (adapter == "free-09-chinese-20260106-6.0.3") {
            installs.push_back({profile, prepare_qnx_guest_shell(qinggan09), 24576, true});
        } else if (adapter == "passion-11-russian-20260403-2.1.4.80") {
            installs.push_back(
                    {profile,
                     prepare_qnx_passion_11713_runtime(read(guest / "qnx-passion-runtime.sh")),
                     24576, true});
        } else {
            installs.push_back({profile, prepare_qnx_guest_shell(qinggan11), 21210, false});
        }
    }

    need(!installs.empty(), "profiles with a QNX definition");

    for (const auto &install : installs) {
        const auto &bytes = install.bytes;
        const auto image = root / ".local/profiles" / install.profile / "qnx/ifs2_la.img";
        auto slot = install.slot;

        if (std::filesystem::is_regular_file(image)) {
            slot = ssplash_slot(read_qnx_imagefs_file(read(image), "ifs_display.img"),
                                install.zero_padding);
            need(slot == install.slot, install.profile + " ssplash slot is " +
                                               std::to_string(slot) + " bytes, the test expects " +
                                               std::to_string(install.slot));
        }

        need(bytes.size() <= slot, install.profile + " runtime needs " +
                                           std::to_string(bytes.size()) + " bytes of the " +
                                           std::to_string(slot) + "-byte ssplash slot");
        std::cout << install.profile << ": installed " << bytes.size() << " of " << slot
                  << " bytes, margin " << slot - bytes.size()
                  << (std::filesystem::is_regular_file(image) ? " (OEM image)\n" : "\n");
    }

    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';

    return 1;
}
