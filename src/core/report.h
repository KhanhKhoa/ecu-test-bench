#pragma once
#include "config.h"
#include "traffic.h"

namespace bb {

// One line of a report log. t: seconds since the start of the run.
struct LogEntry {
    double t = 0;
    enum K { Info, Pass, Fail, Warning, Tx, Rx, RxPending, RxNegative } k = Info;
    std::string id, text;
    double ms = -1;      // Rx: time since the request was sent
    bool block = false;  // TransferData traffic, folded in the report
    std::vector<std::string> detail;  // decoded response
};
LogEntry udsEntry(double t, bool tx, const Bytes& d, double ms = -1, const Bytes& req = {});
std::string frameText(const CanFrame& f, const DbcMessage* m);

struct ReportItem {
    std::string title, note;
    enum V { NotRun, Running, Passed, Failed, Skipped, Neutral } verdict = NotRun;
    double start = 0, duration = 0;
    std::vector<LogEntry> log;
};
struct ReportDoc {
    std::string title, kind;
    std::chrono::system_clock::time_point start;
    double duration = 0;
    bool ok = false;
    std::string error;  // why the run ended early
    std::vector<std::pair<std::string, std::string>> info;
    std::vector<LogFile> files;
    std::vector<ReportItem> items;
    std::string html() const;
};
// Channels and diagnostic addressing in words, so that a report shows what it was run against.
std::vector<std::pair<std::string, std::string>> setupInfo(const Config& cfg);
// Folder for the files of a run: dir, or "reports" next to the source if dir is empty.
std::string logFolder(const std::string& source, const std::string& dir);
// Creates a chosen folder and checks that it is writable, so that this does not come up only after a long run.
bool checkLogDir(const std::string& dir, std::string& err);
// Files of one run: <logFolder>\<name>_<date>_<time>, without extension. Creates the folder and avoids existing files.
std::string runBase(const std::string& source, std::chrono::system_clock::time_point start, const std::string& dir = "");

}  // namespace bb
