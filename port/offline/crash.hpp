// A crash leaves a report instead of a game that vanishes: userdata\crash\<time>.dmp and .txt (what, where, this PC, the end of the log).
#pragma once
#include <string>

namespace nobk::boot {
void crash_reports(const std::wstring &userdata, const char *title, bool tell);   // tell: a message box says where the report is
void report_system();                                                              // "[report]" lines at the start of the log
std::string version();                                                             // resources\nobk_version.txt, "" = not a release
}  // namespace nobk::boot
