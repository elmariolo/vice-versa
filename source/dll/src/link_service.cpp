// The phone link, inside the DLL (from phone_link.cpp of the add-on project).
// The link to the phone (it was a program of its own): it finds the phone with adb, starts the
// unchanged scrcpy server on it, decodes its H.264 video into the shared
// memory (link.h), sends touches and call keys, watches calls and messages,
// and runs the bridge to the phone menu app (menu_bridge.h).
// Changes from the program: no console (what it said goes to the log), and no
// questions: it connects by itself (the last phone, USB, or the phone that
// Wireless debugging announces on the network with mDNS). Pairing comes with
// the in-game menu.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <wincodec.h>
#include <urlmon.h>
#include <iphlpapi.h>

#include "link_service.h"
#include "phone_state.h"
#include "game_icons.h"
#include "log.h"

#include "adb_text.h"
#include "link_say.h"
#include "decoder.h"
#include "game_menu.h"
#include "menu_protocol.h"
#include "png.h"
#include "link.h"
#include "phone_watch.h"
#include "ringtone_sound.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace vrp {
namespace {

constexpr char kServerVersion[] = "5.1";  // must be the version of the server file
constexpr char kOnPhone[] = "/data/local/tmp/viceversa-scrcpy.jar";

Link *g_link;
std::atomic<bool> g_stop{false};
std::atomic<bool> g_streaming{false};
std::atomic<SOCKET> g_socket{INVALID_SOCKET};
std::atomic<uint32_t> g_video{0};  // width << 16 | height

void stop() {
    g_stop = true;
    if (const SOCKET s = g_socket.exchange(INVALID_SOCKET); s != INVALID_SOCKET) closesocket(s);
}

// --- adb -----------------------------------------------------------------------------------

std::string g_adb;

struct Process {
    PROCESS_INFORMATION info{};
    ~Process() { end(); }
    void end() {
        if (!info.hProcess) return;
        TerminateProcess(info.hProcess, 0);
        CloseHandle(info.hProcess), CloseHandle(info.hThread);
        info = {};
    }
    bool running() const { return info.hProcess && WaitForSingleObject(info.hProcess, 0) == WAIT_TIMEOUT; }
};

// --- every program the mod starts lives in one job ----------------------------------------
// The job ends its programs when the game ends, also when the game is killed: Windows
// closes our handle of the job then, and KILL_ON_JOB_CLOSE ends all that is in it.
HANDLE g_job = nullptr;
std::atomic<bool> g_killed{false};      // after this, no new program starts
std::atomic<bool> g_server_ours{false}; // the adb server was started by us
std::atomic<HANDLE> g_server{nullptr};  // our adb server (to end it if it left the job)

void make_job() {
    g_job = CreateJobObjectA(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    // BREAKAWAY_OK: a program that asks to leave may leave (else Windows refuses to start it);
    // we end our adb server by its process id for that case.
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
    if (!g_job || !SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &limits, sizeof limits))
        link_printf("Cannot make the job for adb (error %lu): adb may stay on after the game.\n", GetLastError());
}

// Starts a program without a window, in the job. It gets only `out` (or nothing) of the
// game's handles: the game's own handles never reach adb or its server.
bool create_child(std::string line, HANDLE out, PROCESS_INFORMATION &info) {
    if (g_killed) return false;
    STARTUPINFOEXA si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = out;
    DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED;
    std::vector<char> attributes;
    if (out) {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        attributes.resize(size);
        auto *list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        if (InitializeProcThreadAttributeList(list, 1, 0, &size) &&
            UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &out, sizeof out, nullptr, nullptr)) {
            si.lpAttributeList = list;
            flags |= EXTENDED_STARTUPINFO_PRESENT;
        }
    }
    const bool ok = CreateProcessA(nullptr, line.data(), nullptr, nullptr, out != nullptr, flags, nullptr, nullptr,
                                   &si.StartupInfo, &info) != 0;
    if (si.lpAttributeList) DeleteProcThreadAttributeList(si.lpAttributeList);
    if (!ok) return false;
    if (g_job && !AssignProcessToJobObject(g_job, info.hProcess)) {
        static bool told = false;
        if (!told) told = true, link_printf("Cannot put adb in the job (error %lu).\n", GetLastError());
    }
    if (g_killed) TerminateProcess(info.hProcess, 0);  // the game closed meanwhile
    ResumeThread(info.hThread);
    return true;
}

bool start(Process &p, const std::string &arguments, HANDLE out) {
    return create_child("\"" + g_adb + "\" " + arguments, out, p.info);
}

// Runs adb and returns its exit code, with its text in `text`.
int adb(const std::string &arguments, std::string *text = nullptr) {
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE in = nullptr, out = nullptr;
    if (!CreatePipe(&in, &out, &inherit, 0)) return -1;
    SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
    Process p;
    const bool ok = start(p, arguments, out);
    CloseHandle(out);
    std::string all;
    char part[512];
    DWORD n;
    while (ok && ReadFile(in, part, sizeof part, &n, nullptr) && n) all.append(part, n);
    CloseHandle(in);
    DWORD code = DWORD(-1);
    if (ok) WaitForSingleObject(p.info.hProcess, 20000), GetExitCodeProcess(p.info.hProcess, &code);
    if (text) *text = all;
    return int(code);
}

// The adb server must not get our pipe, or reading from the pipe never ends.
void start_adb_server() {
    Process p;
    if (start(p, "start-server", nullptr)) WaitForSingleObject(p.info.hProcess, 20000);
}

bool adb_server_runs() {
    const SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in to{AF_INET, htons(5037)};
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const bool runs = connect(s, reinterpret_cast<sockaddr *>(&to), sizeof to) == 0;
    closesocket(s);
    return runs;
}


// --- what the in-game menu shows ----------------------------------------------------------
std::mutex g_status_lock;
LinkStatus g_status;
uint64_t g_pairing_seen = 0; // when mDNS last showed a phone with its pairing code

template <size_t N> void put_text(char (&to)[N], const std::string &from) {
    const size_t n = std::min(from.size(), N - 1);
    std::memcpy(to, from.data(), n);
    to[n] = 0;
}

void set_state(LinkState state, bool wireless = false) {
    std::lock_guard<std::mutex> lock(g_status_lock);
    g_status.state = state;
    g_status.wireless = wireless;
}

void set_off(const std::string &why) {
    std::lock_guard<std::mutex> lock(g_status_lock);
    g_status.state = LinkState::Off;
    put_text(g_status.detail, why);
}

void set_result(int result, const std::string &text) {
    std::lock_guard<std::mutex> lock(g_status_lock);
    g_status.result = result;
    put_text(g_status.result_text, text);
    ++g_status.result_number;
}

std::string g_folder; // mods\\Vice-Versa\\, with the backslash at the end
std::string folder() { return g_folder; }

bool exists(const std::string &path) { return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES; }
// --- adb: downloads it from Google if it is not in this folder ----------------------------

constexpr char kPlatformTools[] = "https://dl.google.com/android/repository/platform-tools-latest-windows.zip";
constexpr const char *kAdbFiles[] = {"adb.exe", "AdbWinApi.dll", "AdbWinUsbApi.dll"};

// Runs a program of Windows and waits for it. True: it worked.
bool run_quietly(std::string line) {
    PROCESS_INFORMATION info{};
    if (!create_child(line, nullptr, info)) return false;
    WaitForSingleObject(info.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess), CloseHandle(info.hThread);
    return code == 0;
}

std::string missing_adb_files() {
    std::string missing;
    for (const char *name : kAdbFiles)
        if (!exists(folder() + name)) missing += std::string("  ") + name + "\n";
    return missing;
}

// Downloads Google's platform-tools and takes only the three files of adb out of the zip.
bool download_adb() {
    char windows[MAX_PATH] = "C:\\Windows";
    GetEnvironmentVariableA("SystemRoot", windows, MAX_PATH);
    const std::string zip = folder() + "platform-tools-download.zip", here = folder();
    link_printf("Downloading adb from Google (about 7 MB):\n  %s\n", kPlatformTools);
    DeleteFileA(zip.c_str());
    const HRESULT got = URLDownloadToFileA(nullptr, kPlatformTools, zip.c_str(), 0, nullptr);
    if (FAILED(got)) {
        link_printf("The download did not work (error %lx). Is this PC on the internet?\n", static_cast<unsigned long>(got));
        return false;
    }
    link_puts("Taking adb.exe, AdbWinApi.dll and AdbWinUsbApi.dll out of the zip ...");
    // tar.exe comes with Windows 10 and 11, and reads zip files.
    const std::string tar = std::string(windows) + "\\System32\\tar.exe";
    std::string list;
    for (const char *name : kAdbFiles) list += std::string(" \"platform-tools/") + name + "\"";
    bool ok = exists(tar) && run_quietly("\"" + tar + "\" -xf \"" + zip + "\" -C \"" + here.substr(0, here.size() - 1) +
                                         "\" --strip-components=1" + list);
    if (!ok || !missing_adb_files().empty()) {
        // Else PowerShell: it opens the zip and copies only these three files.
        std::string names;
        for (const char *name : kAdbFiles) names += std::string(names.empty() ? "" : ",") + "'" + name + "'";
        const std::string script =
            "Add-Type -AssemblyName System.IO.Compression.FileSystem;"
            "$z=[IO.Compression.ZipFile]::OpenRead('" + zip + "');"
            "foreach($e in $z.Entries){if(@(" + names + ") -contains $e.Name -and $e.FullName -like 'platform-tools/*')"
            "{[IO.Compression.ZipFileExtensions]::ExtractToFile($e,(Join-Path '" + here + "' $e.Name),$true)}};$z.Dispose()";
        run_quietly("\"" + std::string(windows) + "\\System32\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoProfile -NonInteractive -Command \"" +
                    script + "\"");
    }
    DeleteFileA(zip.c_str());
    const std::string missing = missing_adb_files();
    if (!missing.empty()) {
        link_printf("These files could not be taken out of the zip:\n%s", missing.c_str());
        return false;
    }
    link_puts("adb is ready.\n");
    return true;
}

// The last address that "adb connect" took. The phone keeps its IP address in a home network.
std::string saved_phone() {
    char text[80] = "";
    if (FILE *f = std::fopen((folder() + "last-phone.txt").c_str(), "r")) std::fgets(text, sizeof text, f), std::fclose(f);
    const std::string address = trimmed(text);
    return is_address(address) ? address : "";
}

void save_phone(const std::string &address) {
    if (FILE *f = std::fopen((folder() + "last-phone.txt").c_str(), "w")) std::fprintf(f, "%s\n", address.c_str()), std::fclose(f);
}

// The first line of what adb said, without a period at the end: it goes inside our sentence.
std::string adb_line(const std::string &text) {
    std::string first = trimmed(text.substr(0, text.find('\n')));
    while (!first.empty() && first.back() == '.') first.pop_back();
    return first;
}


// The address of a phone whose Wireless debugging announces itself (mDNS), from "adb mdns services".
std::string find_connect(const std::string &services) {
    for (const auto &row : table(services))
        if (row.size() >= 3 && starts(row[1], "_adb-tls-connect") && safe_text(row[2])) return row[2];
    return {};
}

// adb can list one phone twice on Wi-Fi: once by the address we connected to, and once by
// the name it found on the network (adb-XXXX._adb-tls-connect._tcp). If all the devices
// that are ready are the same phone (same serial number), returns the one to use.
std::string same_phone(const std::string &devices) {
    static std::string asked, answer; // adb is asked again only when the list changes
    if (devices == asked) return answer;
    asked = devices, answer.clear();
    std::vector<std::string> ready;
    for (const auto &row : table(devices))
        if (row.size() >= 2 && !starts(row[0], "emulator-") && starts(row[1], "device") && safe_text(row[0]))
            ready.push_back(row[0]);
    if (ready.size() < 2) return answer;
    std::string serial, best;
    for (const std::string &device : ready) {
        std::string text;
        if (adb("-s \"" + device + "\" shell getprop ro.serialno", &text)) return answer;
        const std::string id = trimmed(text);
        if (id.empty() || (!serial.empty() && id != serial)) return answer;  // really two phones
        serial = id;
        // A cable first, then the address we connected to, then the network name.
        const bool usb = device.find(':') == std::string::npos && device.find("._adb-tls") == std::string::npos;
        if (best.empty() || usb || (device.find("._adb-tls") == std::string::npos && best.find("._adb-tls") != std::string::npos))
            best = device;
    }
    answer = best;
    link_printf("adb lists the same phone %zu times; using one of them.\n", ready.size());
    return answer;
}

// Waits for one phone that is ready. No questions here (the program asked in its console):
// it connects the last phone, a phone on the cable, or the phone that announces itself on
// the network. Returns its adb serial, which is never shown.
std::string wait_for_phone() {
    std::string said, tried;
    uint64_t tried_at = 0;
    if (const std::string last = saved_phone(); !last.empty()) {
        std::string text;
        adb("connect \"" + last + "\"", &text);
    }
    for (int tick = 0; !g_stop; Sleep(250), ++tick) {
        if (tick % 4) continue;  // adb once per second
        std::string text;
        adb("devices", &text);
        Found found = find_phone(text);
        if (found.serial.empty() && starts(found.problem, "More than one"))
            if (const std::string one = same_phone(text); !one.empty())
                found = {one, "", one.find(':') != std::string::npos || one.find("._adb-tls") != std::string::npos};
        if (!found.serial.empty()) {
            link_printf("Phone found%s. Starting the link ...\n", found.wireless ? " on Wi-Fi" : "");
            set_state(LinkState::Connecting, found.wireless);
            return found.serial;
        }
        std::string services, problem = found.problem;
        adb("mdns services", &services);
        {
            // A phone that shows its pairing code now: the menu fills in its address.
            const std::string pairing = find_pairing(services);
            std::lock_guard<std::mutex> lock(g_status_lock);
            const uint64_t at = GetTickCount64();
            if (!pairing.empty()) put_text(g_status.pairing, pairing), g_pairing_seen = at;
            else if (at - g_pairing_seen > 4000) g_status.pairing[0] = 0;
        }
        // Wireless debugging on, the phone known: connect to the address it announces (its port changes).
        const std::string address = find_connect(services);
        const uint64_t now = GetTickCount64();
        if (!address.empty() && (address != tried || now - tried_at > 15000)) {
            tried = address, tried_at = now;
            std::string answer;
            adb("connect \"" + address + "\"", &answer);
            if (connect_worked(answer)) {
                save_phone(address);
                link_printf("Connected to the phone on Wi-Fi (%s).\n", address.c_str());
                continue;  // the next "adb devices" finds it
            }
        }
        if (problem == kConnectGuide && phone_on_wifi(services))
            problem = "Wireless debugging is on, but the phone does not know this PC yet: pair it once (F11 in the game).";
        else if (problem == kConnectGuide)
            problem = "No phone found yet. Turn on USB debugging (cable) or Wireless debugging (Wi-Fi) on the phone.";
        if (problem != said) link_printf("%s\n", problem.c_str());
        said = problem;
        set_state(starts(problem, "Look at the phone")    ? LinkState::Unauthorized
                  : starts(problem, "The phone is there") ? LinkState::NotReady
                  : starts(problem, "More than one")      ? LinkState::Several
                  : starts(problem, "Wireless debugging") ? LinkState::WifiNotPaired
                                                          : LinkState::NoPhone);
    }
    return {};
}

// --- the video -----------------------------------------------------------------------------

bool receive(SOCKET s, uint8_t *to, size_t size) {
    while (size) {
        const int n = recv(s, reinterpret_cast<char *>(to), int(std::min<size_t>(size, 1 << 20)), 0);
        if (n <= 0) return false;
        to += n, size -= size_t(n);
    }
    return true;
}

uint32_t be32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

SOCKET connect_to(int port, bool first_socket) {
    const SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in to{AF_INET, htons(u_short(port))};
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const BOOL yes = TRUE;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&yes), sizeof yes);
    // adb accepts before the server on the phone listens. The server's first byte says that it is there.
    const DWORD wait = 2000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&wait), sizeof wait);
    uint8_t first;
    if (connect(s, reinterpret_cast<sockaddr *>(&to), sizeof to) == 0 && (!first_socket || receive(s, &first, 1))) {
        const DWORD forever = 0;  // a still screen sends nothing
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&forever), sizeof forever);
        return s;
    }
    closesocket(s);
    return INVALID_SOCKET;
}

// Returns when the video ends. The format is in scrcpy's app/src/demuxer.c, version 5.1.
const char *play(SOCKET s) {
    uint8_t head[12];
    if (!receive(s, head, 4)) return "the phone closed the link";
    if (be32(head) != 0x68323634) return "the phone did not send H.264 video";
    Decoder decoder;
    bool ready = false;
    std::vector<uint8_t> packet;
    size_t config = 0;  // bytes at the start of `packet` that wait for the next picture
    uint64_t count = 0, busy = 0, since = GetTickCount64();
    LARGE_INTEGER per_second;
    QueryPerformanceFrequency(&per_second);
    while (receive(s, head, 12)) {
        if (head[0] & 0x80) {  // a new size: the start, or the phone was turned
            const uint32_t w = be32(head + 4), h = be32(head + 8);
            if (!w || !h || w > 4096 || h > 4096) return "the phone sent a wrong picture size";
            if (!decoder.start(w, h)) return "the Windows H.264 decoder does not start";
            link_printf("Picture size %ux%u\n", w, h);
            g_video = w << 16 | h;
            ready = true, config = 0;
            continue;
        }
        const uint32_t size = be32(head + 8);
        if (!ready || !size || size > 16u << 20) return "the phone sent a wrong packet";
        packet.resize(config + size);
        if (!receive(s, packet.data() + config, size)) break;
        if (head[0] & 0x40) {
            config += size;
            if (config > 1u << 20) return "the phone sent a wrong packet";
            continue;
        }
        config = 0;
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        const bool ok = decoder.decode(packet.data(), DWORD(packet.size()), [&](const Nv12 &p) {
            to_phone(p, g_link->next(), kPictureW, kPictureH);
            g_link->publish();
            if (!g_streaming.exchange(true)) link_puts("Linked. In the game: open the phone and hold T. End hides it.");
            ++count;
        });
        if (!ok) return "the video cannot be decoded";
        QueryPerformanceCounter(&b);
        busy += uint64_t(b.QuadPart - a.QuadPart);
        if (const uint64_t now = GetTickCount64(); now - since >= 10000) {
            link_printf("%.0f pictures per second, %.1f ms each\n", double(count) * 1000 / double(now - since),
                        count ? double(busy) * 1000 / double(per_second.QuadPart) / double(count) : 0.0);
            count = busy = 0, since = now;
        }
    }
    return "the phone closed the link";
}

// --- touches and keys ----------------------------------------------------------------------

struct Message {
    uint8_t data[40];
    int size = 0;
    Message &add(uint64_t v, int bytes) {
        while (bytes--) data[size++] = uint8_t(v >> 8 * bytes);
        return *this;
    }
};

// The format is in scrcpy's ControlMessageReader.java, version 5.1.
bool write(SOCKET s, const Input &i) {
    const auto put = [s](const Message &m) { return send(s, reinterpret_cast<const char *>(m.data), m.size, 0) == m.size; };
    const uint32_t video = g_video;
    const int vw = int(video >> 16), vh = int(video & 0xffff);
    if (!vw || !vh) return true;
    const Fit f = fit(vw, vh, kPictureW, kPictureH);
    const int x = std::clamp((i.x - f.left) * vw / f.w, 0, vw - 1), y = std::clamp((i.y - f.top) * vh / f.h, 0, vh - 1);
    const auto place = [&](Message &m) { m.add(uint32_t(x), 4).add(uint32_t(y), 4).add(uint32_t(vw), 2).add(uint32_t(vh), 2); };
    Message m;
    switch (i.kind) {
        case Input::Down:
        case Input::Up:
        case Input::Move:
            m.add(2, 1).add(i.kind == Input::Down ? 0 : i.kind == Input::Up ? 1 : 2, 1).add(uint64_t(-2), 8);  // -2: a finger
            place(m);
            return put(m.add(i.kind == Input::Up ? 0 : 0xffff, 2).add(0, 4).add(0, 4));
        case Input::Scroll: {
            const auto notches = [](int v) { return uint16_t(int16_t(std::clamp(v * 32767 / 1600, -32767, 32767))); };  // 16 notches: full range
            m.add(3, 1);
            place(m);
            return put(m.add(notches(i.side), 2).add(notches(i.value), 2).add(0, 4));
        }
        case Input::Key:
        case Input::Back:
            for (int up = 0; up < 2; ++up) {
                Message k;
                if (i.kind == Input::Back) k.add(4, 1).add(uint64_t(up), 1);  // Back, or wake the screen
                else k.add(0, 1).add(uint64_t(up), 1).add(uint32_t(i.value), 4).add(0, 4).add(0, 4);
                if (!put(k)) return false;
            }
            return true;
        default: return true;
    }
}

void write_inputs(SOCKET s, const std::atomic<bool> &done) {
    Input i;
    while (g_link->inputs.take(i)) {}  // from before the link
    // ponytail: looks every 2 ms. Use a named event if this thread ever costs anything.
    for (; !done; Sleep(2))
        while (g_link->inputs.take(i))
            if (!write(s, i)) return;
}

void play_and_report(SOCKET s, SOCKET control) {
    g_socket = s;
    std::atomic<bool> done{false};
    std::thread writer(write_inputs, control, std::cref(done));
    const char *end = g_stop ? "" : play(s);
    g_streaming = false;
    g_video = 0;
    done = true;
    shutdown(control, SD_BOTH);
    writer.join();
    closesocket(control);
    g_link->alive = 0;
    std::memset(g_link->phone, 0, sizeof g_link->phone);
    std::memset(g_link->picture, 0, sizeof g_link->picture);
    if (const SOCKET open = g_socket.exchange(INVALID_SOCKET); open != INVALID_SOCKET) closesocket(open);
    if (!g_stop) link_printf("Link ended: %s.\n", end);
}

// --- calls and messages --------------------------------------------------------------------

void copy_text(char *to, size_t size, const std::string &from) {
    size_t n = std::min(from.size(), size - 1);
    while (n && n < from.size() && (from[n] & 0xc0) == 0x80) --n;  // not in the middle of a character
    std::memcpy(to, from.data(), n);
    to[n] = 0;
}

void watch_phone(HANDLE pipe) {
    PhoneWatch watch;
    std::string line;
    char part[4096];
    DWORD n;
    while (ReadFile(pipe, part, sizeof part, &n, nullptr) && n)
        for (DWORD i = 0; i < n; ++i) {
            if (part[i] != '\n') {
                if (line.size() < 4000) line += part[i];
                continue;
            }
            for (const PhoneEvent &e : watch.feed(line)) {
                Alert a{};
                a.kind = e.kind == PhoneEvent::Message   ? Alert::Message
                         : e.kind == PhoneEvent::Ringing ? Alert::Ringing
                         : e.kind == PhoneEvent::InCall  ? Alert::InCall
                                                         : Alert::CallEnded;
                copy_text(a.app, sizeof a.app, e.app);
                copy_text(a.name, sizeof a.name, e.name);
                g_link->alerts.put(a);
            }
            line.clear();
        }
    CloseHandle(pipe);
    Alert end{};
    end.kind = Alert::CallEnded;  // nobody can tell us now that the phone stopped ringing
    g_link->alerts.put(end);
}

#include "link_menu_bridge.h"

void link_phone(const std::string &server) {
    const std::string phone = wait_for_phone();
    if (g_stop) return;
    const std::string to = "-s \"" + phone + "\" ";
    std::string text;
    if (adb(to + "push \"" + server + "\" " + kOnPhone, &text)) {
        link_printf("Cannot copy the server to the phone:\n%s\n", text.c_str());
        return Sleep(3000);
    }
    char id[16];
    std::snprintf(id, sizeof id, "%08x", std::random_device{}() & 0x7fffffff);
    if (adb(to + "forward tcp:0 localabstract:scrcpy_" + id, &text)) {
        link_printf("Cannot open the link:\n%s\n", text.c_str());
        return Sleep(3000);
    }
    const int port = std::atoi(text.c_str());
    prepare_app(to);  // CAPTURA: la app del menu del juego
    const bool named = adb(to + "shell settings get global device_name", &text) == 0;
    copy_text(g_link->phone, sizeof g_link->phone, named ? phone_name(text) : "");

    Process shell;  // no console in the game: its output is dropped
    start(shell, to + "shell CLASSPATH=" + kOnPhone + " app_process / com.genymobile.scrcpy.Server " + kServerVersion +
                     " scid=" + id + " log_level=warn tunnel_forward=true audio=false control=true clipboard_autosync=false video_codec=h264" +
                     " max_size=1024 max_fps=60 send_device_meta=false",
          nullptr);
    SOCKET s = INVALID_SOCKET;
    for (int i = 0; i < 100 && s == INVALID_SOCKET && !g_stop && shell.running(); ++i) {
        s = connect_to(port, true);
        if (s == INVALID_SOCKET) Sleep(100);
    }
    const SOCKET control = s == INVALID_SOCKET ? s : connect_to(port, false);
    if (control != INVALID_SOCKET) {
        SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
        HANDLE in = nullptr, out = nullptr;
        Process watcher;
        std::thread reader;
        if (CreatePipe(&in, &out, &inherit, 0)) {
            SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
            start(watcher, to + "shell \"" + kWatchScript + "\"", out);
            CloseHandle(out);
            reader = std::thread(watch_phone, in);
        }
        play_and_report(s, control);
        watcher.end();
        if (reader.joinable()) reader.join();
    }
    else if (!g_stop) link_puts("The server on the phone did not start.");
    adb(to + "forward --remove tcp:" + std::to_string(port));
    forget_app(to);  // CAPTURA
    shell.end();
    if (!g_stop) Sleep(2000);
}


// The process that listens on adb's port 5037 (the adb server), 0: none.
DWORD adb_server_pid() {
    ULONG size = 0;
    GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0);
    std::vector<uint8_t> buffer(size + 4096);
    size = ULONG(buffer.size());
    if (GetExtendedTcpTable(buffer.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) != NO_ERROR) return 0;
    const auto *table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID *>(buffer.data());
    for (DWORD i = 0; i < table->dwNumEntries; ++i)
        if (ntohs(u_short(table->table[i].dwLocalPort)) == 5037) return table->table[i].dwOwningPid;
    return 0;
}

// Ends every program of the mod: the job (adb, its shells, its server) and our adb server.
// Only kernel calls, so that it also works while the game is ending (DllMain).
void kill_children() noexcept {
    g_killed = true;
    if (g_job) TerminateJobObject(g_job, 0);
    if (const HANDLE server = g_server.exchange(nullptr)) {
        TerminateProcess(server, 0);
        CloseHandle(server);
    }
}

void service() {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) || FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        link_puts("Windows parts for video are missing: the link is off.");
        set_off("Windows parts for the video are missing (Media Foundation).");
        return;
    }
    g_link = open_link();
    if (!g_link) return void(link_puts("Cannot open the shared memory: the link is off."));
    make_job();
    std::thread([] {
        bool was = false;
        for (; !g_stop; Sleep(250)) {
            const bool now = g_streaming;
            if (now) g_link->alive = GetTickCount64();
            if (now != was) {
                std::lock_guard<std::mutex> lock(g_status_lock);
                if (now) g_status.state = LinkState::Linked, put_text(g_status.phone, g_link->phone);
                else if (g_status.state == LinkState::Linked) g_status.state = LinkState::NoPhone, g_status.phone[0] = 0;
            }
            was = now;
        }
    }).detach();
    set_state(LinkState::Starting);
    std::thread(menu_bridge, false).detach();

    const std::string server = folder() + "scrcpy-server-v" + kServerVersion;
    char local[MAX_PATH] = "";
    GetEnvironmentVariableA("LOCALAPPDATA", local, MAX_PATH);
    // adb: the one in this folder, with its two DLLs. Else it comes from Google, or the one of Android Studio.
    g_adb = folder() + "adb.exe";
    if (const std::string missing = missing_adb_files(); !missing.empty()) {
        link_printf("adb is not complete in %s. Missing:\n%s", folder().c_str(), missing.c_str());
        const std::string studio = std::string(local) + "\\Android\\Sdk\\platform-tools\\adb.exe";
        if (!download_adb()) {
            if (exists(studio)) {
                g_adb = studio;
                link_printf("Using the adb of Android Studio instead: %s\n", studio.c_str());
            } else {
                link_printf("Copy adb.exe, AdbWinApi.dll and AdbWinUsbApi.dll from Google's platform-tools to %s. The link is off.\n",
                            folder().c_str());
                set_off("adb is missing: copy adb.exe, AdbWinApi.dll and AdbWinUsbApi.dll to mods\\Vice-Versa.");
                return;
            }
        }
    }
    if (!exists(server))
        return set_off("scrcpy-server-v5.1 is missing in mods\\Vice-Versa."), void(link_printf("%s is missing (it comes in the zip of the mod). The link is off.\n", server.c_str()));
    if (!exists(folder() + kAppFile))
        link_printf("Note: %s is not in %s. Without it, the phone menu app is not installed or updated.\n", kAppFile, folder().c_str());
    const bool ours = !adb_server_runs();
    start_adb_server();
    if (ours) {
        g_server_ours = true;
        const DWORD pid = adb_server_pid();
        if (const HANDLE server = pid ? OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr) {
            BOOL in_job = FALSE;
            if (g_job) IsProcessInJob(server, g_job, &in_job);
            g_server = server;
            link_printf("adb server started (pid %lu, %s): it ends with the game.\n", pid, in_job ? "in the mod's job" : "outside the job");
        } else {
            link_puts("adb server started, but its process was not found: it ends with the game if it stayed in the job.");
        }
    } else {
        link_puts("An adb server of another program already runs: it is left on when the game ends.");
    }
    while (!g_stop) link_phone(server);
}

std::atomic<bool> g_busy{false};

void set_busy(bool busy) {
    g_busy = busy;
    std::lock_guard<std::mutex> lock(g_status_lock);
    g_status.busy = busy;
}

// The host of "host:port".
std::string host_of(const std::string &address) { return address.substr(0, address.rfind(':')); }

// After pairing: the phone announces its connect address with mDNS (another port). Connect to it.
void connect_after_pairing(const std::string &paired) {
    for (int i = 0; i < 10 && !g_stop; ++i, Sleep(1000)) {
        std::string services;
        adb("mdns services", &services);
        for (const auto &row : table(services)) {
            if (row.size() < 3 || !starts(row[1], "_adb-tls-connect") || !safe_text(row[2])) continue;
            if (host_of(row[2]) != host_of(paired)) continue;
            std::string answer;
            adb("connect \"" + row[2] + "\"", &answer);
            if (connect_worked(answer)) {
                save_phone(row[2]);
                link_printf("Connected to the phone on Wi-Fi (%s).\n", row[2].c_str());
                set_result(1, "Paired and connected. The video starts in a few seconds.");
                return;
            }
        }
    }
    set_result(1, "Paired. If it does not connect by itself, type the IP address and port shown in "
                  "\"Wireless debugging\" (not the pairing ones) and choose Connect.");
}

} // namespace

namespace {

std::atomic<uint32_t> g_qr_round{0}; // a new QR code or a cancel ends the wait of the last one

std::string random_text(size_t n) {
    static const char kChars[] = "abcdefghijkmnopqrstuvwxyz23456789";
    std::random_device random;
    std::string out;
    for (size_t i = 0; i < n; ++i) out += kChars[random() % (sizeof kChars - 1)];
    return out;
}

void set_qr(bool waiting, const std::string &text) {
    std::lock_guard<std::mutex> lock(g_status_lock);
    g_status.qr_waiting = waiting;
    put_text(g_status.qr_text, text);
}

// The phone scanned the QR code: it announces a pairing service with our name (mDNS).
// Then "adb pair" with our password, and connect.
void wait_for_scan(uint32_t round, std::string name, std::string password) {
    const uint64_t until = GetTickCount64() + 120000;
    while (!g_stop && g_qr_round == round && GetTickCount64() < until) {
        std::string services;
        adb("mdns services", &services);
        std::string address;
        for (const auto &row : table(services))
            if (row.size() >= 3 && row[0] == name && starts(row[1], "_adb-tls-pairing") && safe_text(row[2])) address = row[2];
        if (address.empty()) {
            Sleep(1000);
            continue;
        }
        if (g_qr_round != round) return;
        set_qr(false, "");
        set_busy(true);
        link_printf("The phone scanned the QR code (%s). Pairing ...\n", address.c_str());
        std::string text;
        adb("pair \"" + address + "\" " + password, &text);
        if (pair_worked(text)) {
            link_puts("Paired. This PC is now known to the phone.");
            set_result(1, "Paired. Connecting ...");
            connect_after_pairing(address);
        } else {
            link_printf("Not paired: %s\n", adb_line(text).c_str());
            set_result(-1, "Not paired. Make a new QR code and scan it again.");
        }
        set_busy(false);
        return;
    }
    if (g_qr_round == round) {
        set_qr(false, "");
        if (!g_stop) set_result(-1, "No phone scanned the QR code in 2 minutes. Make a new one to try again.");
    }
}

} // namespace

bool link_service_qr_start() noexcept
{
    if (g_adb.empty() || g_killed || g_busy)
        return false;
    const uint32_t round = ++g_qr_round;
    // The name and the password only for this code. The password never goes to the log.
    const std::string name = "vrp-" + random_text(8), password = random_text(10);
    set_qr(true, "WIFI:T:ADB;S:" + name + ";P:" + password + ";;");
    link_printf("QR code for pairing made (%s); waiting for the phone to scan it.\n", name.c_str());
    std::thread(wait_for_scan, round, name, password).detach();
    return true;
}

void link_service_qr_cancel() noexcept
{
    ++g_qr_round;
    set_qr(false, "");
}

LinkStatus link_service_status() noexcept
{
    std::lock_guard<std::mutex> lock(g_status_lock);
    LinkStatus s = g_status;
    put_text(s.last_phone, saved_phone());
    return s;
}

bool link_service_pair(const std::string& address, const std::string& code) noexcept
{
    if (!is_address(address) || !is_code(code) || g_adb.empty() || g_killed || g_busy.exchange(true))
        return false;
    set_busy(true);
    link_printf("Pairing with %s ...\n", address.c_str()); // the code never goes to the log
    std::thread([address, code] {
        std::string text;
        adb("pair \"" + address + "\" " + code, &text);
        if (pair_worked(text)) {
            link_puts("Paired. This PC is now known to the phone.");
            set_result(1, "Paired. Connecting ...");
            connect_after_pairing(address);
        } else {
            link_printf("Not paired: %s\n", adb_line(text).c_str());
            set_result(-1, "Not paired. The code or the port is wrong, or the code window closed on "
                           "the phone. Ask the phone for a new code and try again.");
        }
        set_busy(false);
    }).detach();
    return true;
}

bool link_service_connect(const std::string& address) noexcept
{
    if (!is_address(address) || g_adb.empty() || g_killed || g_busy.exchange(true))
        return false;
    set_busy(true);
    std::thread([address] {
        std::string text;
        adb("connect \"" + address + "\"", &text);
        if (connect_worked(text)) {
            save_phone(address);
            link_printf("Connected to %s.\n", address.c_str());
            set_result(1, "Connected. The video starts in a few seconds.");
        } else {
            link_printf("Not connected to %s: %s\n", address.c_str(), adb_line(text).c_str());
            set_result(-1, "Not connected. Check the IP address and port of \"Wireless debugging\" "
                           "(phone and PC on the same network). If it was never paired, pair it first.");
        }
        set_busy(false);
    }).detach();
    return true;
}

void link_service_stop() noexcept
{
    if (g_killed.exchange(true))
        return;
    stop(); // the link loop ends, its video socket closes
    if (const SOCKET app = g_app.exchange(INVALID_SOCKET); app != INVALID_SOCKET)
        closesocket(app);
    const bool ours = g_server_ours.load();
    kill_children();
    // If our server left the job and was started again later, it has another pid: end it too.
    if (ours)
        if (const DWORD pid = adb_server_pid())
            if (const HANDLE server = OpenProcess(PROCESS_TERMINATE, FALSE, pid)) {
                TerminateProcess(server, 0);
                CloseHandle(server);
            }
    log_line("link: stopped; adb and every program of the mod were ended");
}

void link_service_kill_now() noexcept
{
    kill_children();
}

bool link_service_start(const std::string& folder_with_slash) noexcept
{
    static bool started = false;
    if (started)
        return false;
    started = true;
    g_folder = folder_with_slash;
    std::thread([] { service(); }).detach();
    log_line("link: started in the DLL (files in %s)", g_folder.c_str());
    return true;
}

} // namespace vrp
