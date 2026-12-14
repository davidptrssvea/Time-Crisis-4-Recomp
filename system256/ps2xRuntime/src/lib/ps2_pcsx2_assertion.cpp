#include <cstdio>
#include <cstdlib>

// Referenced by the runtime to link this object before the third-party archives.
void ps2xUseLocalAssertionHandler() noexcept {}

// PCSX2's desktop assertion dialog is unsuitable for a library running in a
// hidden test. Exit this process after recording the original diagnostic.
void pxOnAssertFail(const char *file, int line, const char *function, const char *message)
{
    std::fprintf(stderr, "%s:%d: %s: %s\n", file, line, function, message);
    std::fflush(stderr);
    std::_Exit(EXIT_FAILURE);
}
