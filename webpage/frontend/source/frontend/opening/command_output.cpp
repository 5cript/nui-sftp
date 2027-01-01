#include <frontend/opening/command_output.hpp>

namespace NuiSftpPage::Opening::CommandOutput
{
    std::vector<TerminalLine> diskSpace()
    {
        return {
            {.text = "Filesystem      Size  Used Avail Use% Mounted on"},
            {.text = "/dev/vda1        78G   31G   44G  42% /"},
            {.text = "tmpfs           1.9G     0  1.9G   0% /dev/shm"},
        };
    }

    std::vector<TerminalLine> uptime()
    {
        return {{.text = " 21:27:02 up 41 days,  6:12,  1 user,  load average: 0.08, 0.05, 0.01"}};
    }

    std::vector<TerminalLine> lastRequests()
    {
        return {
            {.text = "203.0.113.81 - - [01/Jan/2027:21:26:20 +0000] \"GET /about.html HTTP/2.0\" 200 312"},
            {.text = "198.51.100.7 - - [01/Jan/2027:21:26:48 +0000] \"GET /css/main.css HTTP/2.0\" 200 412"},
            {.text = "203.0.113.81 - - [01/Jan/2027:21:26:57 +0000] \"GET /blog/winter.html HTTP/2.0\" 200 284"},
        };
    }
}
