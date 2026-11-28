// C++ runtime acceptance: static constructors, exceptions, RTTI, the standard containers, iostream into the USB log, and
// <fstream>/<dirent.h> over the SD card through the POSIX layer (src/posix_fatfs.c). Every check prints one "cxx-test:" line; the
// last line is "cxx-test: PASS" or "cxx-test: FAIL n". SD checks report "skip" without a card. Read it with: apxtool debug log.
#include <appotech/debug.h>
#include <appotech/soc.h>
#include <appotech/usb.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <unordered_map>
#include <vector>

namespace {
int failures;
// The log ring is read destructively and holds 4 KiB, so the report is kept and printed again every 15 s for a late reader.
char report[3072];
size_t report_length;
[[gnu::format(printf, 1, 2)]] void note(const char *format, ...) {
    va_list args;
    va_start(args, format);
    int n = std::vsnprintf(report + report_length, sizeof(report) - report_length, format, args);
    va_end(args);
    if (n > 0) report_length = std::min(sizeof(report) - 1, report_length + static_cast<size_t>(n));
}
void check(const char *name, bool ok) {
    note("cxx-test: %-28s %s\n", name, ok ? "ok" : "FAILED");
    if (!ok) ++failures;
}
void wait_serving_usb(uint32_t ms) {
    uint32_t start = apx_ticks(), duration = ms * 32768u / 1000u;
    while (apx_ticks() - start < duration) {
        apx_debug_poll();
        apx_maintenance();
    }
}

// Constructors run in definition order within a translation unit, before main().
std::vector<int> construction_order;
struct Recorder {
    int id;
    explicit Recorder(int i) : id(i) { construction_order.push_back(i); }
};
Recorder first(1), second(2);
const std::string global_text = std::string("global") + "-string";

struct Shape {
    virtual ~Shape() = default;
    virtual int area() const = 0;
};
struct Square : Shape {
    int side;
    explicit Square(int s) : side(s) {}
    int area() const override { return side * side; }
};
struct Circle : Shape {
    int area() const override { return 3; }
};

struct CustomError : std::runtime_error {
    int code;
    explicit CustomError(int c) : std::runtime_error("custom"), code(c) {}
};
[[gnu::noinline]] int deep_throw(int depth) {
    if (depth == 0) throw CustomError(42);
    std::string keep_alive(32, 'x'); // destructor must run during unwinding
    return deep_throw(depth - 1) + static_cast<int>(keep_alive.size());
}
int destroyed;
struct Guard {
    ~Guard() { ++destroyed; }
};

int counter_calls;
int &counter() {
    static int value = ++counter_calls; // function-local static: initialised once
    return value;
}

void test_language() {
    check("static constructors", construction_order == std::vector<int>{1, 2} && global_text == "global-string");
    counter();
    counter();
    check("function-local static", counter_calls == 1);

    std::unique_ptr<Shape> shapes[] = {std::make_unique<Square>(4), std::make_unique<Circle>()};
    check("virtual dispatch", shapes[0]->area() == 16 && shapes[1]->area() == 3);
    check("dynamic_cast", dynamic_cast<Square *>(shapes[0].get()) && !dynamic_cast<Square *>(shapes[1].get()));
    check("typeid", typeid(*shapes[0]) == typeid(Square) && typeid(*shapes[1]) != typeid(Square));

    bool caught = false;
    try {
        Guard g;
        deep_throw(5);
    } catch (const CustomError &e) {
        caught = e.code == 42 && std::strcmp(e.what(), "custom") == 0;
    }
    check("throw/catch through frames", caught && destroyed == 1);

    caught = false;
    try {
        std::vector<int> v(3);
        (void)v.at(10);
    } catch (const std::out_of_range &) {
        caught = true;
    }
    check("library throws out_of_range", caught);

    caught = false;
    try {
        throw 7;
    } catch (...) {
        caught = true;
    }
    check("catch (...)", caught);
}

void test_library() {
    std::vector<std::string> words{"pear", "apple", "fig"};
    std::sort(words.begin(), words.end());
    check("vector + sort", words == std::vector<std::string>{"apple", "fig", "pear"});

    std::map<std::string, int> ordered{{"b", 2}, {"a", 1}};
    std::unordered_map<int, std::string> hashed;
    for (int i = 0; i < 100; ++i) hashed[i] = std::to_string(i * i);
    check("map + unordered_map", ordered.begin()->first == "a" && hashed[12] == "144" && hashed.size() == 100);

    auto shared = std::make_shared<int>(5);
    std::weak_ptr<int> weak = shared;
    std::function<int(int)> add = [shared](int x) { return x + *shared; };
    check("shared_ptr + function", add(2) == 7 && weak.use_count() == 2);

    std::ostringstream out;
    out << 42 << ' ' << 3.25 << ' ' << std::hex << 255;
    check("ostringstream (ints, double)", out.str() == "42 3.25 ff");
    std::istringstream in("17 2.5 word");
    int i = 0;
    double d = 0;
    std::string w;
    in >> i >> d >> w;
    check("istringstream", i == 17 && d == 2.5 && w == "word");
    check("to_string(double)", std::to_string(1.5) == "1.500000");
    check("stod", std::stod("6.125") == 6.125);

    std::cout << "cxx-test: std::cout reaches the log" << std::endl;
    std::cerr << "cxx-test: std::cerr reaches the log" << std::endl;
}

void test_files() {
    struct stat root {};
    if (stat("/", &root) != 0) {
        note("cxx-test: SD checks                    skip (no card)\n");
        return;
    }
    mkdir("/cxxtest", 0777); // may already exist
    check("chdir + getcwd", chdir("/cxxtest") == 0 && std::string(getcwd(nullptr, 0)) == "/cxxtest");
    {
        std::ofstream file("round.txt", std::ios::trunc);
        file << "line one\n" << 12345 << ' ' << 0.75 << '\n';
        check("ofstream write", file.good());
    }
    {
        std::ifstream file("/cxxtest/round.txt");
        std::string line;
        int n = 0;
        double x = 0;
        std::getline(file, line);
        file >> n >> x;
        check("ifstream read back", line == "line one" && n == 12345 && x == 0.75);
    }
    {
        std::ofstream file("../cxxtest/round.txt", std::ios::app);
        file << "appended\n";
    }
    // "line one\n" (9) + "12345 0.75\n" (11) + "appended\n" (9)
    struct stat st {};
    bool stat_ok = stat("round.txt", &st) == 0 && S_ISREG(st.st_mode);
    check("stat size after append", stat_ok && st.st_size == 29);
    if (stat_ok && st.st_size != 29) note("cxx-test:   size was %lld\n", static_cast<long long>(st.st_size));

    std::FILE *raw = std::fopen("0:/cxxtest/raw.bin", "wb");
    bool raw_ok = raw && std::fwrite("abc", 1, 3, raw) == 3 && std::fclose(raw) == 0;
    check("plain fopen", raw_ok);

    int seen = 0;
    if (DIR *dir = opendir("/cxxtest")) {
        while (dirent *e = readdir(dir))
            if (!std::strcmp(e->d_name, "round.txt") || !std::strcmp(e->d_name, "raw.bin")) ++seen;
        closedir(dir);
    }
    check("opendir/readdir", seen == 2);

    check("rename + unlink", rename("raw.bin", "raw2.bin") == 0 && access("raw.bin", F_OK) != 0 && unlink("raw2.bin") == 0);
    check("missing file fails", !std::ifstream("/cxxtest/none.txt").is_open());
    chdir("/");
}
} // namespace

int main() {
    apx_usb_init();
    wait_serving_usb(1500); // let the launcher finish talking to the debug link
    test_language();
    test_library();
    test_files();
    if (failures)
        note("cxx-test: FAIL %d\n", failures);
    else
        note("cxx-test: PASS\n");
    for (;;) {
        std::fwrite(report, 1, report_length, stdout);
        wait_serving_usb(15000);
    }
}
