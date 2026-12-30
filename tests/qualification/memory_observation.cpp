#include "memory_observation.hpp"

#include <algorithm>
#include <limits>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <cerrno>
#include <charconv>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace afterimage::qualification::memory {
    namespace {
        struct Unavailable {
            const char* reason;
        };

        void require(bool success, const char* reason)
        {
            if (!success)
                throw Unavailable { reason };
        }

        Bytes scaled(Bytes value, Bytes unit)
        {
            require(unit && value <= std::numeric_limits<Bytes>::max() / unit,
                "invalid unit or byte count overflow");
            return value * unit;
        }

        Bytes remaining(Bytes limit, Bytes usage)
        {
            return limit > usage ? limit - usage : 0;
        }

        void constrain(std::optional<Bytes>& margin, Bytes bytes)
        {
            margin = margin ? std::min(*margin, bytes) : bytes;
        }

#ifdef _WIN32
        void readWindows(Reading& result)
        {
            MEMORYSTATUSEX status {};
            status.dwLength = sizeof(status);
            PERFORMANCE_INFORMATION info {};
            require(GlobalMemoryStatusEx(&status) && GetPerformanceInfo(&info, sizeof(info)),
                "Windows memory counters unavailable");
            require(status.ullTotalPhys && status.ullAvailPhys <= status.ullTotalPhys
                    && status.ullTotalVirtual && status.ullAvailVirtual <= status.ullTotalVirtual
                    && status.ullAvailPageFile <= status.ullTotalPageFile && info.CommitLimit
                    && info.PageSize && !(info.PageSize & (info.PageSize - 1)),
                "inconsistent Windows memory counters");
            result.accounting = Accounting::Windows;
            result.total = status.ullTotalPhys;
            result.available = status.ullAvailPhys;
            // Despite its name, ullAvailPageFile is the process's remaining commit.
            result.processCommit = std::min(status.ullAvailPageFile, status.ullAvailVirtual);
            result.systemCommit = remaining(scaled(info.CommitLimit, info.PageSize),
                scaled(info.CommitTotal, info.PageSize));

            BOOL inJob = FALSE;
            require(IsProcessInJob(GetCurrentProcess(), nullptr, &inJob) != FALSE,
                "unknown Windows job membership");
            if (inJob) {
                // A null handle queries the immediate job. Its aggregate peak is
                // a conservative upper bound on current charge, even on Windows 7.
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION job {};
                require(QueryInformationJobObject(nullptr, JobObjectExtendedLimitInformation,
                            &job, sizeof(job), nullptr)
                        != FALSE,
                    "Windows job limits unavailable");
                const auto flags = job.BasicLimitInformation.LimitFlags;
                if (flags & JOB_OBJECT_LIMIT_JOB_MEMORY)
                    result.containment = remaining(job.JobMemoryLimit, job.PeakJobMemoryUsed);
                if (flags & JOB_OBJECT_LIMIT_PROCESS_MEMORY) {
                    PROCESS_MEMORY_COUNTERS_EX counters {};
                    require(GetProcessMemoryInfo(GetCurrentProcess(),
                                reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                sizeof(counters))
                            != FALSE,
                        "Windows process charge unavailable");
                    constrain(result.processCommit,
                        remaining(job.ProcessMemoryLimit, counters.PrivateUsage));
                }
            }

            const HANDLE low = CreateMemoryResourceNotification(LowMemoryResourceNotification);
            require(low != nullptr, "Windows memory pressure notification unavailable");
            BOOL signalled = FALSE;
            const BOOL queried = QueryMemoryResourceNotification(low, &signalled);
            CloseHandle(low);
            require(queried != FALSE, "Windows memory pressure query failed");
            result.pressure = signalled != FALSE;
            result.diagnostic = inJob ? "Windows, immediate job" : "Windows";
        }
#else
        Bytes number(const std::string& token)
        {
            Bytes value = 0;
            const auto end = token.data() + token.size();
            const auto parsed = std::from_chars(token.data(), end, value);
            require(parsed.ec == std::errc {} && parsed.ptr == end, "invalid Linux counter");
            return value;
        }

        std::string singleLine(const std::string& path)
        {
            std::ifstream input(path);
            std::string text;
            require(std::getline(input, text) && input.peek() == std::char_traits<char>::eof()
                    && !input.bad(),
                "missing or malformed Linux control file");
            return text;
        }

        // /proc/meminfo and /proc/self/status label these fields kB (1024 bytes).
        Bytes procBytes(std::istream& input, const char* key)
        {
            input.clear();
            input.seekg(0);
            std::string line;
            while (std::getline(input, line)) {
                std::istringstream fields(line);
                std::string label, value, unit, extra;
                if ((fields >> label) && label == key) {
                    require((fields >> value >> unit) && unit == "kB" && !(fields >> extra),
                        "malformed Linux KiB field");
                    return scaled(number(value), 1024);
                }
            }
            throw Unavailable { "missing Linux KiB field" };
        }

        void processLimit(Reading& result, int resource, const char* key)
        {
            rlimit limit {};
            require(getrlimit(resource, &limit) == 0, "process limit query failed");
            if (limit.rlim_cur != RLIM_INFINITY) {
                std::ifstream status("/proc/self/status");
                constrain(result.processCommit, remaining(limit.rlim_cur, procBytes(status, key)));
            }
        }

        bool memoryController(const std::string& path)
        {
            // cgroup.subtree_control can legitimately be empty.
            std::ifstream controllers(path);
            std::string controller;
            while (controllers >> controller) {
                if (controller == "memory")
                    return true;
            }
            require(controllers.eof() && !controllers.bad(), "inaccessible cgroup controllers");
            return false;
        }

        void collectEvents(const std::string& group, Bytes& counter)
        {
            std::ifstream input(group + "/memory.events");
            std::string line;
            unsigned seen = 0;
            while (std::getline(input, line)) {
                std::istringstream fields(line);
                std::string name, value, extra;
                require((fields >> name >> value) && !(fields >> extra), "invalid memory.events");
                const unsigned bit = name == "high" ? 1 : name == "max" ? 2 : name == "oom" ? 4
                    : name == "oom_kill" ? 8 : 0;
                if (bit) {
                    const Bytes count = number(value);
                    require(!(seen & bit) && count <= std::numeric_limits<Bytes>::max() - counter,
                        "duplicate or overflowing memory.events");
                    seen |= bit;
                    counter += count;
                }
            }
            require(input.eof() && !input.bad() && seen == 15, "incomplete memory.events");
        }

        Bytes readContainment(Reading& result)
        {
            // Qualify Ubuntu's unified v2 mount only. Reject a delegated subtree
            // mounted as the root, where the outer limits may be invisible.
            const auto path = singleLine("/proc/self/cgroup");
            std::string group = "/sys/fs/cgroup";
            require(path.rfind("0::/", 0) == 0 && memoryController(group + "/cgroup.controllers")
                    && access("/sys/fs/cgroup/memory.current", F_OK) < 0 && errno == ENOENT,
                "expected a visible unified cgroup v2 root");
            std::istringstream components(path.substr(4));
            std::string child;
            Bytes events = 0;
            while (std::getline(components, child, '/')) {
                require(!child.empty() && child != "." && child != "..", "invalid cgroup path");
                // Controls exist in a child only if delegated by its parent.
                if (!memoryController(group + "/cgroup.subtree_control"))
                    break;
                group += "/" + child;
                const auto current = number(singleLine(group + "/memory.current"));
                for (const auto* field : { "/memory.max", "/memory.high" }) {
                    const auto token = singleLine(group + field);
                    if (token == "max")
                        continue;
                    const auto limit = number(token);
                    result.total = std::min(result.total, limit);
                    constrain(result.containment, remaining(limit, current));
                    result.available = std::min(result.available, *result.containment);
                    result.pressure |= current >= limit;
                }
                collectEvents(group, events);
            }
            require(path == singleLine("/proc/self/cgroup"), "cgroup membership changed");
            return events;
        }

        bool stalled()
        {
            // PSI is optional. Treat at least 1% full stalls over ten seconds
            // as pressure. The kernel writes avg10 with two decimal places.
            std::ifstream input("/proc/pressure/memory");
            if (!input)
                return false;
            std::string line;
            while (std::getline(input, line)) {
                if (line.rfind("full ", 0) != 0)
                    continue;
                std::istringstream fields(line.substr(5));
                std::string avg;
                fields >> avg;
                const auto point = avg.find('.');
                require(avg.rfind("avg10=", 0) == 0 && point != std::string::npos
                        && avg.size() == point + 3 && number(avg.substr(point + 1)) <= 99,
                    "malformed memory pressure reading");
                return number(avg.substr(6, point - 6)) >= 1;
            }
            throw Unavailable { "incomplete memory pressure reading" };
        }

        Bytes readLinux(Reading& result)
        {
            // Read one coherent set of kernel fields once, including both sides
            // of the strict system commit subtraction.
            std::ifstream meminfo("/proc/meminfo");
            std::stringstream info;
            info << meminfo.rdbuf();
            require(info.good() && !meminfo.bad(), "unavailable Linux meminfo");
            result.total = procBytes(info, "MemTotal:");
            result.available = procBytes(info, "MemAvailable:");
            require(result.total && result.available <= result.total, "inconsistent MemAvailable");
            const auto mode = number(singleLine("/proc/sys/vm/overcommit_memory"));
            require(mode <= 2, "unknown Linux overcommit mode");
            if (mode == 2) {
                result.accounting = Accounting::Strict;
                result.systemCommit = remaining(
                    procBytes(info, "CommitLimit:"), procBytes(info, "Committed_AS:"));
            } else {
                // Non-strict accounting can legitimately exceed CommitLimit.
                result.accounting = mode == 0 ? Accounting::Heuristic : Accounting::Always;
            }
            processLimit(result, RLIMIT_AS, "VmSize:");
            processLimit(result, RLIMIT_DATA, "VmData:");
            result.pressure = stalled();
            const Bytes events = readContainment(result);
            require(mode == number(singleLine("/proc/sys/vm/overcommit_memory")),
                "overcommit mode changed");
            result.diagnostic = "Linux, unified cgroup v2";
            return events;
        }
#endif
    }

    Observation Observer::observe(const Clock& clock)
    {
        const auto start = clock.now();
        Reading result;
        try {
#ifdef _WIN32
            readWindows(result);
#else
            // Hierarchical counters overlap. Only a change matters, never the
            // absolute count. Rebaseline conservatively on membership changes.
            const Bytes events = readLinux(result);
            if (previousEvents_ && *previousEvents_ != events)
                result.pressure = true;
            previousEvents_ = events;
#endif
            require(clock.now() >= start, "observation clock moved backwards");
            result.valid = true;
        } catch (const Unavailable& error) {
            result = {};
            result.diagnostic = error.reason;
        } catch (...) {
            result = {};
            result.diagnostic = "memory observation failed";
        }
        return { start, result };
    }
}
