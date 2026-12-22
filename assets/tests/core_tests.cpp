// Tests for the parts of NotePass that do not need a window: encryption,
// payload format, executable trailer, atomic file replacement and the
// update helpers. Run with `ctest` after building.
#include "../src/crypto.h"
#include "../src/image.h"
#include "../src/pathutil.h"
#include "../src/platform.h"
#include "../src/program_size.h"
#include "../src/sha256.h"
#include "../src/updater.h"
#include "../src/vault.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#if !defined(_WIN32)
#  include <csignal>
#  include <sys/resource.h>
#endif

namespace fs = std::filesystem;
using namespace np;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            std::fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                      \
    } while (0)

// Small KDF parameters so the tests run fast.
static SealHeader test_header() {
    SealHeader h = new_seal_header();
    h.kdf.memory_kib = 64;
    h.kdf.passes = 1;
    h.kdf.lanes = 1;
    return h;
}

static void test_sha256() {
    CHECK(sha256_hex("", 0) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256_hex("abc", 3) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(sha256_hex(two, std::strlen(two)) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    std::string million(1000000, 'a');
    Sha256 h;  // feed in odd-sized pieces to exercise buffering
    for (std::size_t i = 0; i < million.size(); i += 777)
        h.update(million.data() + i, std::min<std::size_t>(777, million.size() - i));
    CHECK(h.hex_digest() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

static void test_document_roundtrip() {
    Document d;
    d.text = std::string("Hello, wörld!\n\0binary", 21) + std::string(10000, 'x');
    d.settings.window_width = 1234;
    d.settings.window_height = 777;
    d.settings.font_size = 20;
    d.settings.word_wrap = false;
    d.settings.theme = 2;
    d.settings.color = 3;
    d.settings.font = 2;
    d.settings.on_top = true;
    d.unknown["future.key"] = "kept";

    SecretBytes enc = encode_document(d);
    CHECK(enc.size() % 4096 == 0);
    Document back;
    CHECK(decode_document(enc.data(), enc.size(), back));
    CHECK(back.text == d.text);
    CHECK(back.settings.window_width == 1234);
    CHECK(back.settings.window_height == 777);
    CHECK(back.settings.font_size == 20);
    CHECK(!back.settings.word_wrap);
    CHECK(back.settings.theme == 2);
    CHECK(back.settings.color == 3);
    CHECK(back.settings.font == 2);
    CHECK(back.settings.on_top);
    CHECK(back.unknown["future.key"] == "kept");

    // Empty note encodes and decodes too.
    Document empty;
    SecretBytes e2 = encode_document(empty);
    Document back2;
    CHECK(decode_document(e2.data(), e2.size(), back2));
    CHECK(back2.text.empty());

    // Truncated input is rejected rather than read out of bounds.
    CHECK(!decode_document(enc.data(), 3, back2));
}

static void test_seal_open() {
    SealHeader h = test_header();
    SecretBytes key = derive_key("correct horse", h.salt.data(), h.salt.size(), h.kdf);
    CHECK(key.size() == 32);

    Document d;
    d.text = "secret note";
    auto payload = seal(d, key, h);

    std::string err;
    auto parsed = parse_seal_header(payload, &err);
    CHECK(parsed.has_value());
    CHECK(parsed && parsed->salt == h.salt);
    CHECK(parsed && parsed->kdf.memory_kib == 64);

    // The note text must not appear in the payload.
    std::string blob(payload.begin(), payload.end());
    CHECK(blob.find("secret note") == std::string::npos);

    Document out;
    CHECK(open_sealed(payload, key, out) == OpenResult::Ok);
    CHECK(out.text == "secret note");

    // Same password, same salt => same key.
    SecretBytes again = derive_key("correct horse", parsed->salt.data(), parsed->salt.size(), parsed->kdf);
    CHECK(open_sealed(payload, again, out) == OpenResult::Ok);

    // Wrong password.
    SecretBytes wrong = derive_key("correct horsE", h.salt.data(), h.salt.size(), h.kdf);
    CHECK(open_sealed(payload, wrong, out) == OpenResult::WrongPassword);

    // Any flipped bit (header, ciphertext or tag) is detected.
    for (std::size_t pos : {std::size_t(30), std::size_t(60), std::size_t(100), payload.size() - 1}) {
        auto bad = payload;
        bad[pos] ^= 1;
        CHECK(open_sealed(bad, key, out) != OpenResult::Ok);
    }
    // Changing the stored KDF parameters is detected (header is authenticated).
    {
        auto bad = payload;
        bad[16] ^= 1;  // passes
        CHECK(open_sealed(bad, key, out) != OpenResult::Ok);
    }

    // Two saves of the same note differ (fresh nonce each time).
    auto payload2 = seal(d, key, h);
    CHECK(payload2 != payload);
    CHECK(open_sealed(payload2, key, out) == OpenResult::Ok);

    // Wrong magic / truncated.
    std::vector<std::uint8_t> junk(200, 0x41);
    CHECK(!parse_seal_header(junk, &err));
    std::vector<std::uint8_t> shortp(payload.begin(), payload.begin() + 50);
    CHECK(!parse_seal_header(shortp, &err));
}

static void test_argon2_reference() {
    // RFC 9106 does not cover Argon2id without secret/AD at these sizes, so
    // check determinism and sensitivity instead; Monocypher itself is tested
    // against the RFC vectors upstream.
    std::uint8_t salt[16];
    std::memset(salt, 2, sizeof salt);
    KdfParams p{64, 1, 1};
    SecretBytes a = derive_key("pw", salt, sizeof salt, p);
    SecretBytes b = derive_key("pw", salt, sizeof salt, p);
    SecretBytes c = derive_key("pw2", salt, sizeof salt, p);
    CHECK(std::memcmp(a.data(), b.data(), 32) == 0);
    CHECK(std::memcmp(a.data(), c.data(), 32) != 0);
    KdfParams absurd{1u << 30, 1, 1};
    CHECK(!kdf_params_acceptable(absurd));
}

static void test_image_split_join() {
    std::vector<std::uint8_t> stub(5000);
    for (std::size_t i = 0; i < stub.size(); ++i) stub[i] = static_cast<std::uint8_t>(i * 7);
    std::vector<std::uint8_t> s, p;
    CHECK(split_image(stub, s, p) == SplitResult::NoPayload);
    CHECK(s == stub && p.empty());

    std::vector<std::uint8_t> payload(300, 0x5a);
    auto file = join_image(stub, payload);
    CHECK(file.size() == stub.size() + payload.size() + kTrailerSize);
    CHECK(split_image(file, s, p) == SplitResult::Ok);
    CHECK(s == stub && p == payload);

    // Re-joining a different payload onto the split stub never nests.
    std::vector<std::uint8_t> payload2(10, 1);
    auto file2 = join_image(s, payload2);
    CHECK(split_image(file2, s, p) == SplitResult::Ok);
    CHECK(s == stub && p == payload2);

    // A trailer pointing past the start of the file is "damaged".
    auto bad = file;
    bad[bad.size() - kTrailerSize + 7] = 0x7f;
    CHECK(split_image(bad, s, p) == SplitResult::Damaged);
    CHECK(join_image(stub, {}) == stub);
}

static void test_replace_file() {
    fs::path dir = make_private_temp_dir();
    fs::path target = dir / "NotePass test.bin";
    std::vector<std::uint8_t> v1(100000, 1), v2(123457, 2);
    auto r1 = replace_file_atomically(target, v1);
    CHECK(r1.ok);
    std::vector<std::uint8_t> got;
    CHECK(read_whole_file(target, got, nullptr) && got == v1);
#if !defined(_WIN32)
    fs::permissions(target, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
#endif
    auto r2 = replace_file_atomically(target, v2);
    CHECK(r2.ok);
    CHECK(read_whole_file(target, got, nullptr) && got == v2);
#if !defined(_WIN32)
    // Permissions are kept.
    auto perms = fs::status(target).permissions();
    CHECK((perms & fs::perms::owner_exec) != fs::perms::none);
    CHECK((perms & fs::perms::others_read) == fs::perms::none);
#endif
    // No temporary files remain.
    int count = 0;
    for (auto &e : fs::directory_iterator(dir)) {
        (void)e;
        ++count;
    }
    CHECK(count == 1);
    // Leftover cleanup removes only our own leftovers.
    std::vector<std::uint8_t> small(10, 0);
    replace_file_atomically(dir / ".NotePass test.bin.0123456789ab.tmp", small);
    replace_file_atomically(dir / ".NotePass test.bin.my backup.tmp", small);  // the user's own
    replace_file_atomically(dir / "other.tmp", small);
    remove_leftovers(target);
    CHECK(!fs::exists(dir / ".NotePass test.bin.0123456789ab.tmp"));
    CHECK(fs::exists(dir / ".NotePass test.bin.my backup.tmp"));
    CHECK(fs::exists(dir / "other.tmp"));
    CHECK(fs::exists(target));
    fs::remove_all(dir);
}

static void test_updater_helpers() {
    using namespace np::update;
    CHECK(is_newer("1.0.1", "1.0.0"));
    CHECK(is_newer("1.1", "1.0.9"));
    CHECK(is_newer("2.0.0", "1.99.99"));
    CHECK(is_newer("1.1.0", "1.1.0-beta.2"));
    CHECK(!is_newer("1.1.0-beta.2", "1.1.0"));
    CHECK(!is_newer("0.1", "0.1.0"));
    CHECK(!is_newer("1.0.0", "1.0.0"));
    CHECK(!is_newer("garbage", "1.0.0"));
    CHECK(is_newer("v1.2.0", "1.1.0"));

    CHECK(tag_from_url("https://github.com/a/b/releases/tag/v1.4.2") == std::optional<std::string>("v1.4.2"));
    CHECK(!tag_from_url("https://github.com/a/b/releases"));
    CHECK(!tag_from_url("https://github.com/a/b/releases/tag/"));
    CHECK(!tag_from_url("https://github.com/a/b/releases/tag/v1/../../x"));

    std::string sums =
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855  notepass-linux-x64.tar.gz\n"
        "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD *notepass-windows-x64.exe\n";
    CHECK(checksum_for(sums, "notepass-linux-x64.tar.gz") ==
          std::optional<std::string>("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    CHECK(checksum_for(sums, "notepass-windows-x64.exe") ==
          std::optional<std::string>("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    CHECK(!checksum_for(sums, "notepass-windows-arm64.exe"));

    std::vector<std::uint8_t> tiny(10, 0);
    CHECK(!looks_like_program(tiny));
}

static void test_password_length() {
    CHECK(utf8_length("") == 0);
    CHECK(utf8_length("password") == 8);
    CHECK(utf8_length("äöüß") == 4);
    CHECK(utf8_length("🔑🔑") == 2);
}

// ── Damaged files ────────────────────────────────────────────────────────

using Bytes = std::vector<std::uint8_t>;

static Bytes sealed_note(const std::string &text, SecretBytes *key_out = nullptr) {
    SealHeader h = test_header();
    SecretBytes key = derive_key("pw", h.salt.data(), h.salt.size(), h.kdf);
    Document d;
    d.text = text;
    Bytes payload = seal(d, key, h);
    if (key_out) *key_out = std::move(key);
    return payload;
}

static void test_damaged_is_never_empty() {
    Bytes program;
    CHECK(read_whole_file(current_exe_path(), program, nullptr));
    CHECK(program_size(program) == program.size());
    const Bytes payload = sealed_note("precious");
    const Bytes file = join_image(program, payload);
    Bytes s, p;
    CHECK(program_size(file) == program.size());

    // Damage to any byte of the trailer: the note is still found.
    for (std::size_t i = 1; i <= kTrailerSize; ++i) {
        Bytes bad = file;
        bad[bad.size() - i] ^= 0x5a;
        CHECK(split_image(bad, s, p) == SplitResult::Ok);
        CHECK(p == payload && s == program);
    }
    // Trailer partly or completely cut off, or followed by other bytes.
    for (std::size_t cut : {std::size_t(1), std::size_t(16), kTrailerSize}) {
        Bytes bad(file.begin(), file.end() - static_cast<std::ptrdiff_t>(cut));
        CHECK(split_image(bad, s, p) == SplitResult::Ok);
        CHECK(p == payload && s == program);
    }
    Bytes longer = file;
    longer.insert(longer.end(), 4096, 0);
    CHECK(split_image(longer, s, p) == SplitResult::Ok && p == payload);

    // Cut off inside the note, at any point: damaged, never an empty notepad.
    for (std::size_t keep : {std::size_t(1), std::size_t(50), std::size_t(88), std::size_t(2000), payload.size() - 1}) {
        Bytes bad(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(program.size() + keep));
        CHECK(split_image(bad, s, p) == SplitResult::Damaged);
    }
    // Cut off so far that the end of the program is gone too.
    {
        Bytes bad(program.begin(), program.end() - 700);
        CHECK(split_image(bad, s, p) == SplitResult::Damaged);
    }
    // Trailer and payload header both destroyed.
    Bytes bad = file;
    bad[program.size()] ^= 1;
    bad.back() ^= 1;
    CHECK(split_image(bad, s, p) == SplitResult::Damaged);

    // Universal macOS file: two programs, the size comes from the table.
    Bytes fat(300, 0);
    const std::uint8_t head[] = {0xCA, 0xFE, 0xBA, 0xBE, 0, 0, 0, 2};
    std::memcpy(fat.data(), head, sizeof head);
    fat[8 + 11] = 100, fat[8 + 15] = 50;    // offset 100, size 50
    fat[28 + 11] = 200, fat[28 + 15] = 100;  // offset 200, size 100
    CHECK(program_size(fat) == 300);
    fat[28 + 15] = 101;
    CHECK(program_size(fat) == 0);
}

// ── Failure injection ────────────────────────────────────────────────────

static std::string g_fail_at, g_also_fail, g_exit_at;
static bool inject(const char *step) {
    if (g_exit_at == step) std::_Exit(42);  // like a crash or power loss
    return g_fail_at == step || g_also_fail == step;
}

static int files_in(const fs::path &dir) {
    int n = 0;
    for (auto &e : fs::directory_iterator(dir)) (void)e, ++n;
    return n;
}

static bool holds(const fs::path &file, const Bytes &expected) {
    Bytes got;
    return read_whole_file(file, got, nullptr) && got == expected;
}

static void test_failed_saves() {
    const fs::path dir = make_private_temp_dir();
    const fs::path exe = dir / "NotePass.exe";
    const Bytes program(3u << 20, 7);
    const Bytes v1 = join_image(program, sealed_note("one")), v2 = join_image(program, sealed_note("two"));
    CHECK(replace_file_atomically(exe, v1).ok);

    test_fault = inject;
    for (const char *step : {"write", "sync", "verify", "swap"}) {
#if defined(_WIN32)
        if (std::string(step) == "swap") continue;  // falls through to the aside swap there
#endif
        g_fail_at = step;
        auto r = replace_file_atomically(exe, v2);
        CHECK(!r.ok && !r.error.empty());
        CHECK(holds(exe, v1));
        CHECK(files_in(dir) == 1);
    }

    // The two-step swap used for a running program on Windows.
    const fs::path tmp = dir / ".NotePass.exe.1.tmp", aside = moved_aside_path(exe);
    CHECK(aside.filename() == "NotePass.previous.exe");
    auto prepare = [&] {
        g_fail_at = g_also_fail = "";
        CHECK(replace_file_atomically(exe, v1).ok);
        CHECK(replace_file_atomically(tmp, v2).ok);
    };
    prepare();
    g_fail_at = "aside";
    CHECK(!swap_with_aside(tmp, exe, aside).ok);
    CHECK(holds(exe, v1) && files_in(dir) == 1);

    prepare();
    g_fail_at = "place";  // rolled back
    CHECK(!swap_with_aside(tmp, exe, aside).ok);
    CHECK(holds(exe, v1) && files_in(dir) == 1);

    prepare();
    g_fail_at = "place", g_also_fail = "undo";  // rollback fails too: nothing may be deleted
    auto r = swap_with_aside(tmp, exe, aside);
    CHECK(!r.ok && r.moved_aside == aside);
    CHECK(r.error.find("NotePass.previous.exe") != std::string::npos);
    CHECK(!fs::exists(exe) && holds(aside, v1) && holds(tmp, v2));
    g_fail_at = g_also_fail = "";
    // Starting the moved-aside program brings the original name back ...
    CHECK(restore_moved_aside(aside) == exe);
    CHECK(holds(exe, v1) && !fs::exists(aside));
    // ... but never over an existing file.
    fs::copy_file(exe, aside);
    CHECK(restore_moved_aside(aside) == aside && fs::exists(aside));
    CHECK(restore_moved_aside(exe) == exe);
    fs::remove(aside);

    prepare();
    CHECK(swap_with_aside(tmp, exe, aside).ok);
    CHECK(holds(exe, v2) && holds(aside, v1));
    test_fault = nullptr;

    // Notes in leftovers can be found again.
    fs::rename(aside, dir / ".NotePass.exe.0123456789ab.old");
    auto left = find_leftovers(exe);
    CHECK(left.size() == 1 && has_complete_payload(left[0]));
    CHECK(has_complete_payload(exe));
    remove_leftovers(exe);
    CHECK(files_in(dir) == 1);
    fs::remove_all(dir);
}

#if !defined(_WIN32)
// A real write failure part-way through the file, as on a full disk.
static void test_disk_full() {
    const fs::path dir = make_private_temp_dir();
    const fs::path exe = dir / "NotePass";
    const Bytes v1(100000, 1), v2(4u << 20, 2);
    CHECK(replace_file_atomically(exe, v1).ok);
    std::signal(SIGXFSZ, SIG_IGN);
    rlimit old{};
    getrlimit(RLIMIT_FSIZE, &old);
    rlimit small = old;
    small.rlim_cur = 2500000;
    setrlimit(RLIMIT_FSIZE, &small);
    auto r = replace_file_atomically(exe, v2);
    setrlimit(RLIMIT_FSIZE, &old);
    CHECK(!r.ok && !r.error.empty());
    CHECK(holds(exe, v1) && files_in(dir) == 1);
    fs::remove_all(dir);
}

static void test_file_lock() {
    const fs::path dir = make_private_temp_dir();
    const fs::path exe = dir / "NotePass";
    CHECK(replace_file_atomically(exe, Bytes(10, 1)).ok);
    {
        FileLock first, second;
        CHECK(first.lock(exe) == FileLock::Result::Locked);
        CHECK(second.lock(exe) == FileLock::Result::Busy);
        // The new file is locked before it takes over the name.
        bool locked_before_swap = false;
        auto r = replace_file_atomically(exe, Bytes(20, 2), [&](const fs::path &next) {
            first.prepare(next);
            locked_before_swap = second.lock(next) == FileLock::Result::Busy;
        });
        CHECK(r.ok && locked_before_swap);
        CHECK(second.lock(exe) == FileLock::Result::Busy);  // also before finish()
        first.finish(true);
        CHECK(second.lock(exe) == FileLock::Result::Busy);
        // A failed save keeps the lock on the current file.
        first.prepare(exe);
        first.finish(false);
        CHECK(second.lock(exe) == FileLock::Result::Busy);
    }
    FileLock third;
    CHECK(third.lock(exe) == FileLock::Result::Locked);
    CHECK(third.lock(dir / "missing") == FileLock::Result::Unavailable);
    fs::remove_all(dir);
}
#endif

// The process ends at every step of a save of the running program. Afterwards
// the old or the new note must be complete in the program file, or in the
// moved-aside program that restores itself.
static int crash_child(const char *step) {
    const fs::path exe = current_exe_path();
    Bytes self, stub, payload;
    if (!read_whole_file(exe, self, nullptr)) return 10;
    if (split_image(self, stub, payload) != SplitResult::Ok) return 12;
    g_exit_at = step;
    test_fault = inject;
    return replace_file_atomically(exe, join_image(stub, sealed_note("new"))).ok ? 0 : 11;
}

static void test_crashes() {
    Bytes program;
    CHECK(read_whole_file(current_exe_path(), program, nullptr));
    for (const char *step : {"write", "sync", "verify", "swap", "aside", "place"}) {
        const fs::path dir = make_private_temp_dir();
        const fs::path exe = dir / "NotePass.exe";
        const Bytes before = join_image(program, sealed_note("old"));
        CHECK(replace_file_atomically(exe, before).ok);
        std::string out;
        const int rc = run_capture(exe, {"--crash-child", step}, out);
#if defined(_WIN32)
        CHECK(rc == 42);
#else  // the last two steps exist only on Windows
        CHECK(rc == (std::string(step) == "aside" || std::string(step) == "place" ? 0 : 42));
#endif
        const bool missing = !fs::exists(exe);
#if !defined(_WIN32)
        CHECK(!missing);
#endif
        if (missing) CHECK(restore_moved_aside(moved_aside_path(exe)) == exe);
        CHECK(has_complete_payload(exe));
        if (rc == 42) CHECK(holds(exe, before));
        // The interrupted file never counts as an empty notepad.
        for (const auto &left : find_leftovers(exe)) {
            Bytes file, stub, payload;
            CHECK(read_whole_file(left, file, nullptr));
            if (file.size() > program.size()) CHECK(split_image(file, stub, payload) != SplitResult::NoPayload);
        }
        remove_leftovers(exe);
        fs::remove_all(dir);
    }
}

static void test_own_executable() {
    // The test binary itself has no payload.
    std::vector<std::uint8_t> self, stub, payload;
    CHECK(read_whole_file(current_exe_path(), self, nullptr));
    CHECK(split_image(self, stub, payload) == SplitResult::NoPayload);
    CHECK(update::looks_like_program(self));
}

// A running program rewrites its own file (the real save path). The test
// copies itself to a temp folder and runs the copy with this flag.
static int self_replace_child() {
    fs::path exe = current_exe_path();
    std::vector<std::uint8_t> self, stub, payload;
    if (!read_whole_file(exe, self, nullptr)) return 10;
    split_image(self, stub, payload);
    std::string msg = "payload-" + std::to_string(payload.size());
    std::vector<std::uint8_t> next(msg.begin(), msg.end());
    for (int round = 0; round < 3; ++round) {  // first save moves the running file aside on Windows
        auto r = replace_file_atomically(exe, join_image(stub, next));
        if (!r.ok) {
            std::fprintf(stderr, "%s\n", r.error.c_str());
            return 11;
        }
    }
    return 0;
}

static void test_self_replace() {
    fs::path dir = make_private_temp_dir();
    fs::path copy = dir / current_exe_path().filename();
    fs::copy_file(current_exe_path(), copy);
    std::string out;
    CHECK(run_capture(copy, {"--self-replace-child"}, out) == 0);
    std::vector<std::uint8_t> file, stub, payload, original;
    CHECK(read_whole_file(copy, file, nullptr));
    CHECK(split_image(file, stub, payload) == SplitResult::Ok);
    CHECK(std::string(payload.begin(), payload.end()) == "payload-0");
    CHECK(read_whole_file(current_exe_path(), original, nullptr) && stub == original);
    // The replaced program still runs.
    CHECK(run_capture(copy, {"--self-replace-child"}, out) == 0);
    CHECK(read_whole_file(copy, file, nullptr));
    CHECK(split_image(file, stub, payload) == SplitResult::Ok);
    CHECK(std::string(payload.begin(), payload.end()) == "payload-9");
    // Once the child has exited, the moved-aside file (Windows) can be removed.
    remove_leftovers(copy);
    int count = 0;
    for (auto &e : fs::directory_iterator(dir)) {
        (void)e;
        ++count;
    }
    CHECK(count == 1);
    fs::remove_all(dir);
}

int main(int argc, char **argv) {
    if (argc > 1 && std::strcmp(argv[1], "--self-replace-child") == 0) return self_replace_child();
    if (argc > 2 && std::strcmp(argv[1], "--crash-child") == 0) return crash_child(argv[2]);
    test_self_replace();
    test_password_length();
    test_damaged_is_never_empty();
    test_failed_saves();
    test_crashes();
#if !defined(_WIN32)
    test_disk_full();
    test_file_lock();
#endif
    test_sha256();
    test_document_roundtrip();
    test_seal_open();
    test_argon2_reference();
    test_image_split_join();
    test_replace_file();
    test_updater_helpers();
    test_own_executable();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
