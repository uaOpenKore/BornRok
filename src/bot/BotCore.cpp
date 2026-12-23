#include "bot/BotCore.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <span>
#include <string_view>
#include <vector>

#include <zlib.h>

#include "core/Log.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(UARO_BOT_CORE)
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#if defined(__ANDROID__)
#include <dlfcn.h>
#endif
extern "C" {
extern char** environ;  // no header of macOS has it
extern const unsigned char uaro_bot_common[], uaro_bot_common_end[];
extern const unsigned char uaro_bot_system[], uaro_bot_system_end[];
}
#endif

namespace uaro::bot {
namespace {
namespace stdfs = std::filesystem;

stdfs::path u8path(const std::string& s) { return stdfs::path(std::u8string(s.begin(), s.end())); }

using Blob = std::span<const u8>;

// The two packed files: the bot itself and the Perl of this system.
Blob blob(int which) {
#if !defined(UARO_BOT_CORE)
    (void)which;
    return {};
#elif defined(_WIN32)
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(which == 0 ? 7101 : 7102), MAKEINTRESOURCEW(10));  // RT_RCDATA
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    const auto* p = g ? static_cast<const u8*>(LockResource(g)) : nullptr;
    return p ? Blob(p, SizeofResource(nullptr, r)) : Blob();
#else
    return which == 0 ? Blob(uaro_bot_common, uaro_bot_common_end) : Blob(uaro_bot_system, uaro_bot_system_end);
#endif
}

u32 le32(const u8* p) { return u32(p[0]) | u32(p[1]) << 8 | u32(p[2]) << 16 | u32(p[3]) << 24; }

bool writeFile(const stdfs::path& p, const u8* data, usize n) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(n));
    f.flush();
    return static_cast<bool>(f);
}

// tools/pack_bot_core.py describes the format. With 'repair' only the files that are gone or cut are written.
bool unpack(Blob b, const stdfs::path& dir, bool repair, std::string& why) {
    static constexpr char kMagic[] = "BRBOT1\n";
    if (b.size() < 11 || std::memcmp(b.data(), kMagic, 7) != 0) return why = "the bot is not in this exe", false;
    std::vector<u8> raw(le32(b.data() + 7));
    uLongf n = static_cast<uLongf>(raw.size());
    if (uncompress(raw.data(), &n, b.data() + 11, static_cast<uLong>(b.size() - 11)) != Z_OK || n != raw.size())
        return why = "the packed bot is damaged", false;
    std::error_code ec;
    stdfs::path made;
    for (usize i = 0; i + 7 <= raw.size();) {
        const usize pl = raw[i] | raw[i + 1] << 8;
        if (i + 2 + pl + 5 > raw.size()) return why = "the packed bot is damaged", false;
        const std::string name(reinterpret_cast<const char*>(&raw[i + 2]), pl);
        i += 2 + pl;
        const bool run = raw[i] != 0;
        const usize size = le32(&raw[i + 1]);
        i += 5;
        if (i + size > raw.size()) return why = "the packed bot is damaged", false;
        const stdfs::path p = dir / u8path(name);
        if (repair) {
            std::error_code e2;
            if (stdfs::file_size(p, e2) == size && !e2) {
                i += size;
                continue;
            }
            log::warn("bot: {} was gone from cache/bot, written again", name);
        }
        if (p.parent_path() != made) stdfs::create_directories(made = p.parent_path(), ec);
        if (!writeFile(p, raw.data() + i, size)) return why = "cannot write " + name, false;
        if (run) stdfs::permissions(p, stdfs::perms::owner_exec, stdfs::perm_options::add, ec);
        i += size;
    }
    return true;
}

// The programs of the bot that are not there or cannot be opened: an antivirus can take them away right after they
// are written, and Perl then only says that a module was not found.
std::string missing(const stdfs::path& dir) {
#if defined(_WIN32)
    for (const wchar_t* name : {L"start.exe", L"XSTools.dll", L"src/auto/XSTools/XSTools.dll"}) {
        HANDLE h = CreateFileW((dir / name).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, 0, nullptr);
        const DWORD err = GetLastError();
        if (h == INVALID_HANDLE_VALUE)
            return stdfs::path(name).string() + " is gone or blocked (Windows error " + std::to_string(err) +
                   "), look into the antivirus: " + reinterpret_cast<const char*>(dir.u8string().c_str());
        CloseHandle(h);
    }
#else
    (void)dir;
#endif
    return {};
}

// <data>/cache/bot/<tag>, complete. The bot keeps its tables there too, so an existing folder is left as it is.
bool place(const std::string& dataDir, stdfs::path& dir, std::string& why) {
    uLong crc = crc32(0, nullptr, 0);
    for (int i = 0; i < 2; ++i) {
        const Blob b = blob(i);
        crc = crc32(crc, b.data(), static_cast<uInt>(b.size()));
    }
    char tag[16];
    std::snprintf(tag, sizeof tag, "%08lx", static_cast<unsigned long>(crc & 0xffffffffu));
    const stdfs::path root = u8path(dataDir) / "cache" / "bot";
    dir = root / tag;
    std::error_code ec;
    const stdfs::path mark = dir / "complete";
    if (!stdfs::exists(mark, ec)) {
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 2; ++i)
            if (!unpack(blob(i), dir, false, why)) return false;
        if (!writeFile(mark, nullptr, 0)) return why = "cannot write to " + dataDir, false;
        log::info("bot: program written out to cache/bot/{} in {:.1f} s", tag,
                  std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    } else if (!unpack(blob(1), dir, true, why)) {
        return false;
    }
    if (why = missing(dir); !why.empty()) return false;
    const auto now = stdfs::file_time_type::clock::now();
    stdfs::last_write_time(mark, now, ec);
    // versions nobody has started for a week
    for (auto it = stdfs::directory_iterator(root, ec); !ec && it != stdfs::directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        const auto t = stdfs::last_write_time(it->path() / "complete", e2);
        if (!e2 && it->path() != dir && now - t > std::chrono::hours(24 * 7)) stdfs::remove_all(it->path(), e2);
    }
    return true;
}

// Our language code -> the name of its .mo file in the bot ("" = English)
std::string poName(const std::string& lang) {
    if (lang == "en") return {};
    if (lang == "fil") return "tl";
    if (lang == "zh") return "zh_CN";
    if (lang == "zh_TW") return "zh";
    if (lang == "ms") return "id";  // no Malay there; Indonesian is the closest
    return lang;
}
}  // namespace

// ---- the child process ----------------------------------------------------------------------------------------------

#if defined(_WIN32)
struct BotCore::Process {
    HANDLE process = nullptr, job = nullptr, out = nullptr;

    static std::wstring wide(const std::string& s) { return u8path(s).wstring(); }
    // The bot's Perl knows only the system's 8-bit code page: a folder with other letters goes by its short name.
    static std::wstring shortPath(const stdfs::path& p) {
        const std::wstring w = p.wstring();
        wchar_t buf[1024];
        const DWORD n = GetShortPathNameW(w.c_str(), buf, 1024);
        return n > 0 && n < 1024 ? std::wstring(buf, n) : w;
    }

    bool start(const stdfs::path& dir, const std::vector<std::pair<std::string, std::string>>& env,
               const std::vector<std::wstring>& args, std::string& why) {
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        HANDLE w = nullptr;
        if (!CreatePipe(&out, &w, &sa, 1 << 16)) return why = "no pipe", false;
        SetHandleInformation(out, HANDLE_FLAG_INHERIT, 0);
        HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

        std::wstring block;
        if (wchar_t* cur = GetEnvironmentStringsW()) {
            for (const wchar_t* p = cur; *p != 0; p += std::wcslen(p) + 1) {
                const std::wstring_view v(p);
                const bool ours = std::any_of(env.begin(), env.end(), [&](const auto& e) { return v.starts_with(wide(e.first) + L"="); });
                if (!ours && !v.starts_with(L"PERL")) block += v, block += L'\0';
            }
            FreeEnvironmentStringsW(cur);
        }
        for (const auto& [k, v] : env) block += wide(k) + L"=" + wide(v), block += L'\0';
        block += L'\0';

        const std::wstring exe = (dir / L"start.exe").wstring(), cwd = shortPath(dir);
        std::wstring cmd = L"\"" + exe + L"\"";
        for (const std::wstring& a : args) cmd += L" \"" + a + L"\"";

        STARTUPINFOW si{};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = nul;
        si.hStdOutput = w;
        si.hStdError = w;
        PROCESS_INFORMATION pi{};
        const BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | BELOW_NORMAL_PRIORITY_CLASS,
                                       block.data(), cwd.c_str(), &si, &pi);
        const DWORD err = GetLastError();
        CloseHandle(w);
        if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
        if (!ok) return why = "the bot's program did not start (Windows error " + std::to_string(err) + ")", false;
        process = pi.hProcess;
        // the bot ends with the client, however that one ends
        job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
        lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (job) {
            SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
            AssignProcessToJobObject(job, process);
        }
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        return true;
    }
    // What has come, without waiting; -1 = the program has ended and everything is read.
    int read(char* buf, int n) {
        DWORD avail = 0, got = 0;
        if (!PeekNamedPipe(out, nullptr, 0, nullptr, &avail, nullptr)) return -1;
        if (avail == 0) return WaitForSingleObject(process, 0) == WAIT_OBJECT_0 ? -1 : 0;
        return ReadFile(out, buf, std::min<DWORD>(avail, static_cast<DWORD>(n)), &got, nullptr) ? static_cast<int>(got) : -1;
    }
    // After read() said -1: how it ended, "" = as it should.
    std::string fate() {
        DWORD code = 0;
        if (WaitForSingleObject(process, 500) != WAIT_OBJECT_0 || !GetExitCodeProcess(process, &code) || code == 0) return {};
        char b[32];
        std::snprintf(b, sizeof b, "code 0x%lX", static_cast<unsigned long>(code));
        return b;
    }
    ~Process() {
        if (process) {
            TerminateProcess(process, 0);
            CloseHandle(process);
        }
        if (job) CloseHandle(job);
        if (out) CloseHandle(out);
    }
};
#elif defined(UARO_BOT_CORE)
struct BotCore::Process {
    pid_t pid = -1;
    int out = -1;

    static std::string shortPath(const stdfs::path& p) { return p.string(); }

    // Android runs programs only from the folder of the app's libraries, where libmain.so is too.
    static std::string program([[maybe_unused]] const stdfs::path& dir) {
#if defined(__ANDROID__)
        Dl_info me{};
        if (dladdr(&uaro_bot_common, &me) == 0 || me.dli_fname == nullptr) return {};
        return (stdfs::path(me.dli_fname).parent_path() / "libbotperl.so").string();
#else
        return (dir / "perl").string();
#endif
    }

    bool start(const stdfs::path& dir, const std::vector<std::pair<std::string, std::string>>& env,
               const std::vector<std::string>& args, std::string& why) {
        const std::string perl = program(dir);
        if (access(perl.c_str(), X_OK) != 0) return why = "the bot's program is not there: " + perl, false;
        int p[2];
        if (pipe(p) != 0) return why = "no pipe", false;
        // everything that allocates goes before fork(): the client has other threads
        std::vector<std::string> a{perl, "openkore.pl"};
        a.insert(a.end(), args.begin(), args.end());
        std::vector<char*> av;
        for (std::string& s : a) av.push_back(s.data());
        av.push_back(nullptr);
        std::vector<std::string> e;
        for (char** v = environ; *v != nullptr; ++v) {
            const std::string_view s(*v);
            const bool ours = std::any_of(env.begin(), env.end(), [&](const auto& x) { return s.starts_with(x.first + "="); });
            if (!ours && !s.starts_with("PERL") && !s.starts_with("LD_")) e.emplace_back(s);
        }
        for (const auto& [k, v] : env) e.push_back(k + "=" + v);
        std::vector<char*> ev;
        for (std::string& s : e) ev.push_back(s.data());
        ev.push_back(nullptr);
        const std::string cwd = dir.string();
        const pid_t parent = getpid();
        const long maxFd = std::min(sysconf(_SC_OPEN_MAX), 4096L);

        pid = fork();
        if (pid == 0) {
#if defined(__linux__)
            prctl(PR_SET_PDEATHSIG, SIGKILL);  // the bot ends with the client, however that one ends
#endif
            if (getppid() != parent) _exit(1);
            const int nul = open("/dev/null", O_RDONLY);
            if (nul >= 0) dup2(nul, 0);
            dup2(p[1], 1);
            dup2(p[1], 2);
            for (int fd = 3; fd < maxFd; ++fd) close(fd);  // not the game's sockets
            signal(SIGPIPE, SIG_DFL);
            if (chdir(cwd.c_str()) != 0) _exit(126);
            execve(av[0], av.data(), ev.data());
            _exit(127);
        }
        close(p[1]);
        if (pid < 0) {
            close(p[0]);
            return why = "the bot's program did not start", false;
        }
        out = p[0];
        fcntl(out, F_SETFL, fcntl(out, F_GETFL) | O_NONBLOCK);
        fcntl(out, F_SETFD, FD_CLOEXEC);
        return true;
    }
    int read(char* buf, int n) {
        const ssize_t got = ::read(out, buf, static_cast<usize>(n));
        if (got > 0) return static_cast<int>(got);
        if (got == 0) return -1;
        return errno == EAGAIN || errno == EINTR ? 0 : -1;
    }
    // After read() said -1: how it ended, "" = as it should.
    std::string fate() {
        int st = 0;
        for (int i = 0; i < 50 && pid > 0; ++i) {  // its output is closed a moment before it is gone
            if (waitpid(pid, &st, WNOHANG) == pid) {
                pid = -1;
                if (WIFSIGNALED(st)) return "signal " + std::to_string(WTERMSIG(st));
                return WEXITSTATUS(st) != 0 ? "code " + std::to_string(WEXITSTATUS(st)) : std::string();
            }
            usleep(10000);
        }
        return {};
    }
    ~Process() {
        if (out >= 0) close(out);
        if (pid > 0) {
            kill(pid, SIGKILL);
            int st = 0;
            while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        }
    }
};
#else
struct BotCore::Process {};
#endif

// ---- the bot --------------------------------------------------------------------------------------------------------

BotCore::BotCore() = default;
BotCore::~BotCore() { stop(); }

bool BotCore::available() {
#if defined(UARO_BOT_CORE)
    return true;
#else
    return false;
#endif
}

std::string BotCore::secret() {
    std::random_device rd;
    std::string s;
    for (int i = 0; i < 4; ++i) {
        char b[9];
        std::snprintf(b, sizeof b, "%08x", static_cast<unsigned>(rd()));
        s += b;
    }
    return s;
}

void BotCore::say(char type, const std::string& text, const std::string& domain) {
    lines_.push_back({type, domain, text});
    if (lines_.size() > kMaxLines) lines_.pop_front();
    ++total_;
}

void BotCore::start(Setup s) {
    stop();
    partial_.clear();
    error_.clear();
    charId_ = s.charId;
    setup_ = std::move(s);
    unpacked_ = false;
    state_ = State::Starting;
    worker_ = std::thread([this] { unpack(); });
}

void BotCore::unpack() {
#if defined(UARO_BOT_CORE)
    if (place(setup_.dataDir, dir_, error_)) {
        std::error_code ec;
        stdfs::create_directories(u8path(setup_.charDir) / "logs", ec);
        stdfs::create_directories(u8path(setup_.pluginsDir), ec);
    } else if (error_.empty()) {
        error_ = "the bot could not be written out";
    }
#else
    error_ = "this build has no bot";
#endif
    unpacked_ = true;
}

// Not on the worker: on Linux and Android the system ends the bot together with the THREAD that has started it
// (PR_SET_PDEATHSIG), and the worker is gone at once. On a phone the bot died before its first word (S. 24.12).
void BotCore::launch() {
    worker_.join();
#if defined(UARO_BOT_CORE)
    if (error_.empty()) {
        const Setup& s = setup_;
        const stdfs::path me = u8path(s.charDir), own = u8path(s.pluginsDir);
        const std::string po = poName(s.lang);
        const std::vector<std::pair<std::string, std::string>> env = {
            {"BORNROK_BOT", "127.0.0.1:" + std::to_string(s.port) + " " + s.login + " " + s.password},
            {"LC_ALL", po.empty() ? "C" : po},
            {"PERL_BADLANG", "0"},  // the language is only for the bot's own texts, no such system locale is needed
            {"PERL_NDEBUG", "1"},
#if !defined(_WIN32)
            {"PERL5LIB", (dir_ / "lib").string()},  // start.exe carries its modules
#endif
        };
        proc_ = std::make_unique<Process>();
        const auto path = [](const stdfs::path& p) { return Process::shortPath(p); };
#if defined(_WIN32)
        const std::vector<std::wstring> args = {L"--interface=BornRok", L"--control=" + path(me / "control") + L";control",
                                                L"--plugins=plugins;" + path(own), L"--logs=" + path(me / "logs")};
#else
        const std::vector<std::string> args = {"--interface=BornRok", "--control=" + path(me / "control") + ":control",
                                               "--plugins=plugins:" + path(own), "--logs=" + path(me / "logs")};
#endif
        if (!proc_->start(dir_, env, args, error_)) proc_.reset();
    }
#endif
    if (!error_.empty()) {
        log::warn("bot: {}", error_);
        say('e', error_);
        error_.clear();
        state_ = State::Off;
        return;
    }
    state_ = State::Running;
}

void BotCore::stop() {
    if (worker_.joinable()) worker_.join();
    proc_.reset();
    stopping_ = false;
    state_ = State::Off;
}

void BotCore::stopSoon(double seconds) {
    stopping_ = true;
    stopAt_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<int>(seconds * 1000.0));
}

void BotCore::poll() {
    if (state_ == State::Starting) {
        if (!unpacked_) return;
        launch();
    }
#if defined(UARO_BOT_CORE)
    if (state_ != State::Running) return;
    if (stopping_ && std::chrono::steady_clock::now() > stopAt_) {
        log::info("bot: did not quit in time, ended");
        return stop();
    }
    char buf[8192];
    for (int i = 0; i < 16; ++i) {
        const int n = proc_->read(buf, sizeof buf);
        if (n > 0) take(buf, static_cast<usize>(n));
        if (n == 0) return;
        if (n < 0) {
            if (!partial_.empty()) take("\n", 1);
            const std::string how = proc_->fate();
            log::info("bot: the program has ended{}{}", how.empty() ? "" : ": ", how);
            if (!how.empty() && !stopping_) say('e', "The bot's program has ended: " + how);
            if (const std::string gone = missing(dir_); !gone.empty()) {
                log::warn("bot: {}", gone);
                say('e', gone);
            }
            stop();
            return;
        }
    }
#endif
}

// "type\tdomain\ttext" per line; anything else is Perl itself complaining.
void BotCore::take(const char* p, usize n) {
    partial_.append(p, n);
    usize from = 0;
    for (usize nl; (nl = partial_.find('\n', from)) != std::string::npos; from = nl + 1) {
        std::string l = partial_.substr(from, nl - from);
        if (!l.empty() && l.back() == '\r') l.pop_back();
        const usize a = l.find('\t'), b = a == std::string::npos ? a : l.find('\t', a + 1);
        Line out;
        if (b != std::string::npos) {
            const std::string t = l.substr(0, a);
            out.domain = l.substr(a + 1, b - a - 1);
            out.type = t == "warning" ? 'w' : t == "error" ? 'e' : t == "debug" ? 'd' : out.domain == "success" ? 's' : 'm';
            out.text = l.substr(b + 1);
        } else {
            if (l.empty()) continue;
            out.type = 'e';
            out.text = std::move(l);
            log::warn("bot: {}", out.text);
        }
        lines_.push_back(std::move(out));
        if (lines_.size() > kMaxLines) lines_.pop_front();
        ++total_;
    }
    partial_.erase(0, from);
}

}  // namespace uaro::bot
