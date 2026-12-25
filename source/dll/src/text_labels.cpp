#include "text_labels.h"

#include "log.h"
#include "safe_mem.h"

#include <atomic>
#include <cstdio>

namespace vrp {
namespace {

// From VISE profiles/1.0.2.1.json "text_labels".
constexpr char kExistsPattern[] =
    "56 57 53 48 83 EC 30 48 8D 3D ?? ?? ?? ?? 89 CE 48 89 F9 E8 ?? ?? ?? ?? "
    "48 B8 00 00 00 00 FF FF FF FF";
constexpr char kGetWordsPattern[] =
    "48 8B 41 08 C5 F8 57 C0 49 89 40 18 C4 C1 78 11 00 66 41 C7 40 10 00 00 "
    "48 83 79 08 00 0F 95 C0 C3";
constexpr char kLockExpect[] = "41 57 41 56 56 57 55 53 48 83 EC 28 8B 69 1C 48";
constexpr char kWordsOfExpect[] = "56 57 53 48 83 EC 40 45 31 C9 31 F6 E8 ?? ?? ?? ??";
constexpr char kUnlockExpect[] = "48 8B 01 FF 49 10 75 ?? 49 B8 00 00 00 00 FF FF";
constexpr char kFindEntryExpect[] =
    "41 57 41 56 41 55 41 54 56 57 55 53 48 83 EC 78 C5 F9 7F 74 24 60";

constexpr uint64_t kAnyTable = 0xFFFFFFFF00000000ull;

struct TextEntry {
    const void* const* vtable;
    const char* words;
};

using LockFn = void (*)(void*);
using FindEntryFn = TextEntry* (*)(uint64_t*, uint32_t, bool, void*);

void* g_text_lock = nullptr;
LockFn g_lock = nullptr;
LockFn g_unlock = nullptr;
FindEntryFn g_find_entry = nullptr;
const void* g_get_words = nullptr;
std::atomic<bool> g_ready{false};

bool unique_match(const GameImage& image, const char* text, uint64_t& out) noexcept
{
    Pattern pattern;
    if (!parse_pattern(text, pattern))
        return false;
    const auto matches = scan_code(image, pattern, 2u);
    if (matches.size() != 1u)
        return false;
    out = matches[0];
    return true;
}

// Logs the first bytes at `at`, to see what is there instead.
void log_bytes(const char* what, uint64_t at) noexcept
{
    uint8_t b[24]{};
    if (!safe_copy(b, reinterpret_cast<const void*>(at), sizeof b)) {
        log_line("labels: %s at 0x%llX cannot be read", what, static_cast<unsigned long long>(at));
        return;
    }
    char text[24 * 3 + 1]{};
    for (size_t i = 0; i < sizeof b; ++i)
        snprintf(text + i * 3, 4, "%02X ", b[i]);
    log_line("labels: %s at 0x%llX: %s", what, static_cast<unsigned long long>(at), text);
}

// A function that another mod or the launcher hooked starts with a jump: it still works.
bool hooked_start(uint64_t at) noexcept
{
    uint8_t b[2]{};
    if (!safe_copy(b, reinterpret_cast<const void*>(at), sizeof b))
        return false;
    return b[0] == 0xE9 || (b[0] == 0xFF && b[1] == 0x25) || (b[0] == 0x48 && b[1] == 0xB8) ||
           (b[0] == 0x49 && b[1] == 0xBB);
}

bool follow(uint64_t from, uint32_t offset, const char* expect, const char* name,
            uint64_t& out) noexcept
{
    if (!rel32_target(from + offset, out)) {
        log_line("labels: no call to %s at +0x%X", name, offset);
        log_bytes("the caller", from);
        return false;
    }
    if (!expect || bytes_match(out, expect))
        return true;
    if (hooked_start(out)) {
        log_line("labels: %s is hooked by another mod or the launcher: used as it is", name);
        return true;
    }
    log_line("labels: %s did not match its expected bytes", name);
    log_bytes(name, out);
    return false;
}

struct LockCall {
    LockFn fn;
    void* lock;
};

void lock_thunk(void* user)
{
    auto* call = static_cast<LockCall*>(user);
    call->fn(call->lock);
}

struct FindCall {
    uint32_t label;
    char* out;
    std::size_t cap;
    bool ok;
};

void find_thunk(void* user)
{
    auto* call = static_cast<FindCall*>(user);
    uint64_t selector = kAnyTable;
    TextEntry* const entry = g_find_entry(&selector, call->label, true, nullptr);
    if (!entry || !entry->vtable || entry->vtable[1] != g_get_words || !entry->words)
        return;
    call->ok = safe_cstr(entry->words, call->out, call->cap);
}

} // namespace

bool text_labels_init(const GameImage& image) noexcept
{
    uint64_t exists = 0u, get_words = 0u;
    if (!unique_match(image, kExistsPattern, exists)) {
        log_line("labels: 'exists' pattern not found once; caller names stay as hashes");
        return false;
    }
    if (!unique_match(image, kGetWordsPattern, get_words)) {
        log_line("labels: 'get_words' pattern not found once; caller names stay as hashes");
        return false;
    }
    uint64_t text_lock = 0u, lock = 0u, words_of = 0u, unlock = 0u, find_entry = 0u;
    if (!follow(exists, 0x0Au, nullptr, "the text lock", text_lock) ||
        !follow(exists, 0x14u, kLockExpect, "lock", lock) ||
        !follow(exists, 0x30u, kWordsOfExpect, "words_of", words_of) ||
        !follow(exists, 0x3Eu, kUnlockExpect, "unlock", unlock) ||
        !follow(words_of, 0x0Du, kFindEntryExpect, "find_entry", find_entry)) {
        log_line("labels: a label function did not match its expected bytes");
        return false;
    }
    g_text_lock = reinterpret_cast<void*>(text_lock);
    g_lock = reinterpret_cast<LockFn>(lock);
    g_unlock = reinterpret_cast<LockFn>(unlock);
    g_find_entry = reinterpret_cast<FindEntryFn>(find_entry);
    g_get_words = reinterpret_cast<const void*>(get_words);
    g_ready.store(true, std::memory_order_release);
    log_line("labels: ready (find_entry=+0x%llX)",
             static_cast<unsigned long long>(find_entry - image.base));
    return true;
}

bool text_labels_ready() noexcept
{
    return g_ready.load(std::memory_order_acquire);
}

bool text_label_words(uint32_t label_hash, char* out, std::size_t cap) noexcept
{
    if (!out || cap == 0u)
        return false;
    out[0] = '\0';
    if (label_hash == 0u || !text_labels_ready())
        return false;

    LockCall lock{g_lock, g_text_lock};
    if (!safe_call(lock_thunk, &lock)) {
        g_ready.store(false, std::memory_order_release);
        log_line("labels: the label lock faulted; turning label words off");
        return false;
    }
    FindCall find{label_hash, out, cap, false};
    const bool find_ok = safe_call(find_thunk, &find);
    LockCall unlock{g_unlock, g_text_lock};
    const bool unlock_ok = safe_call(lock_thunk, &unlock);
    if (!find_ok || !unlock_ok) {
        g_ready.store(false, std::memory_order_release);
        log_line("labels: a label lookup faulted; turning label words off");
        out[0] = '\0';
        return false;
    }
    return find.ok;
}

} // namespace vrp
