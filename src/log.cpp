#include "log.h"
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>

namespace {
std::mutex g_mtx;
std::ofstream g_file;
bool g_status = false;
std::map<std::string, std::string> g_last_status;   // key -> "code\ttext"

std::string one_line(std::string s)
{
    for (char &c : s)
        if (c == '\t' || c == '\r' || c == '\n') c = ' ';
    return s;
}

std::string stamp()
{
    using namespace std::chrono;
    const auto now = system_clock::now();
    const std::time_t t = system_clock::to_time_t(now);
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02d:%02d:%02d.%03d", tm.tm_hour, tm.tm_min, tm.tm_sec,
                  static_cast<int>(ms));
    return buf;
}

void write(const char *level, const std::string &msg)
{
    std::lock_guard<std::mutex> lk(g_mtx);
    const std::string line = stamp() + " " + level + " " + msg;
    std::cout << line << std::endl;
    if (g_file.is_open()) g_file << line << std::endl;
}
} // namespace

namespace logx {
void open(const std::string &path)
{
    std::lock_guard<std::mutex> lk(g_mtx);
    g_file.open(path, std::ios::app);
}
void info(const std::string &m) { write("INFO ", m); }
void warn(const std::string &m) { write("WARN ", m); }
void error(const std::string &m) { write("ERROR", m); }

void enable_status(bool on)
{
    std::lock_guard<std::mutex> lk(g_mtx);
    g_status = on;
}

void status(const std::string &key, const std::string &code, const std::string &text)
{
    std::lock_guard<std::mutex> lk(g_mtx);
    if (!g_status) return;
    const std::string v = one_line(code) + "\t" + one_line(text);
    std::string &last = g_last_status[key];
    if (last == v) return;
    last = v;
    std::cout << "@@" << one_line(key) << "\t" << v << std::endl;
}
} // namespace logx
