/**
 * @file    platform/ps5_title.cpp
 * @brief   PlayStation 5 homebrew title setup (docs/PS5.md), adapted from rebluePS5 (BSD-3, ps5/LICENSE.rebluePS5).
 *
 * Everything here runs from the first static constructor, before the SDK's
 * main: standard error to klog, the IEEE floating-point state other x86-64
 * systems start in (a title starts with flush-to-zero and denormals-are-zero,
 * and the platform's pthread_create copies the creator's state to each
 * thread), the working directory set to the title folder, and the
 * switches in /app0/ps5-env.txt (a title gets no environment).
 *
 * /app0/boot.txt records each step and any early crash (signal, rip, stack)
 * before the runtime's own log exists.
 *
 * @license BSD 3-Clause License
 */
#include <rex/platform.h>

#if REX_PLATFORM_PS5

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <initializer_list>
#include <typeinfo>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ps5platform/fp.h>
#include <ps5platform/klog.h>

extern "C" int sceSystemServiceHideSplashScreen(void);
extern "C" int sceSystemServiceLoadExec(const char *path, const char *const *argv);
extern "C" int sceKernelUsleep(uint32_t microseconds);
extern "C" int sceKernelDebugOutText(int channel, const char *text);

namespace tb2::ps5 {

// One line to /app0/boot.txt (opened afresh by the first line of a run,
// written through and closed each time, so it survives a crash) and to klog.
// Safe before main and before the runtime's log exists.
void Breadcrumb(const char *line) {
  static bool started = false;
  const int flags = O_WRONLY | O_CREAT | (started ? O_APPEND : O_TRUNC);
  started = true;
  const int fd = open("/app0/boot.txt", flags, 0666);
  if (fd >= 0) {
    (void)write(fd, line, std::strlen(line));
    (void)write(fd, "\n", 1);
    (void)close(fd);
    (void)chmod("/app0/boot.txt", 0666);  // whatever the umask, FTP must reach it
  }
  char text[512];
  std::snprintf(text, sizeof(text), "[thebigs2] %s\n", line);
  (void)sceKernelDebugOutText(0, text);
}

[[noreturn]] void ExitTitle(int status) {
  std::fprintf(stderr, "exit status %d: asking the shell to close the title\n", status);
  std::fflush(nullptr);
  (void)sceSystemServiceLoadExec("exit", nullptr);
  for (;;)
    sceKernelUsleep(100000);
}

namespace {

void ReadEnvFile() {
  FILE *env = std::fopen("/app0/ps5-env.txt", "r");
  if (!env) {
    Breadcrumb("main: no ps5-env.txt");
    return;
  }
  char line[512];
  while (std::fgets(line, sizeof(line), env)) {
    line[std::strcspn(line, "\r\n")] = '\0';
    char *equals = std::strchr(line, '=');
    if (line[0] == '#' || !equals)
      continue;
    *equals = '\0';
    setenv(line, equals + 1, 1);
    char crumb[600];
    std::snprintf(crumb, sizeof(crumb), "main: ps5-env.txt %s=%s", line, equals + 1);
    Breadcrumb(crumb);
  }
  std::fclose(env);
}

// The console's clock resolution and how long a 16 ms sleep takes: what the game's timing rests on.
void RecordClock() {
  timespec resolution{}, before{}, after{};
  (void)clock_getres(CLOCK_MONOTONIC, &resolution);
  (void)clock_gettime(CLOCK_MONOTONIC, &before);
  (void)sceKernelUsleep(16000);
  (void)clock_gettime(CLOCK_MONOTONIC, &after);
  const long long slept =
      (after.tv_sec - before.tv_sec) * 1000000000LL + (after.tv_nsec - before.tv_nsec);
  char line[128];
  std::snprintf(line, sizeof(line), "title: clock resolution %lld ns, a 16 ms sleep took %lld us",
                resolution.tv_sec * 1000000000LL + resolution.tv_nsec, slept / 1000);
  Breadcrumb(line);
}

bool CopyFile(const char *from, const char *to) {
  const int in = open(from, O_RDONLY);
  if (in < 0) return false;
  const int out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  bool ok = out >= 0;
  static char buffer[64 * 1024];
  ssize_t got = 0;
  while (ok && (got = read(in, buffer, sizeof(buffer))) > 0)
    ok = write(out, buffer, size_t(got)) == got;
  ok = ok && got == 0;
  (void)close(in);
  if (out >= 0) (void)close(out);
  if (out >= 0 && !ok) (void)unlink(to);
  if (ok) (void)chmod(to, 0666);
  return ok;
}

// The game's shaders and pipelines as the runtime lists them in its cache, shipped with the title
// (ps5/merge-shaders.py): they become the cache, so the runtime builds them all while loading
// instead of as they first appear on screen. Done once for each shipped list (seed.txt remembers
// which, by its sizes); what the console adds to its cache afterwards stays.
void SeedShaders() {
  constexpr const char *kNames[] = {"54540830.xsh", "54540830.fbo.vk.xpso", "54540830.fsi.vk.xpso"};
  constexpr const char *kMark = "/app0/cache/shaders/shareable/seed.txt";
  char from[128], to[128], seed[96] = "", used[96] = "";
  struct stat status{};
  for (const char *name : kNames) {
    std::snprintf(from, sizeof(from), "/app0/shader-seed/%s", name);
    const size_t at = std::strlen(seed);
    std::snprintf(seed + at, sizeof(seed) - at, "%lld ",
                  stat(from, &status) == 0 ? static_cast<long long>(status.st_size) : 0ll);
    if (name == kNames[0] && std::strcmp(seed, "0 ") == 0) {
      Breadcrumb("title: no shader list to start from");
      return;
    }
  }
  if (const int mark = open(kMark, O_RDONLY); mark >= 0) {
    (void)read(mark, used, sizeof(used) - 1);
    (void)close(mark);
  }
  if (std::strcmp(seed, used) == 0) {
    Breadcrumb("title: shader list already there");
    return;
  }
  for (const char *folder : {"/app0/cache", "/app0/cache/shaders", "/app0/cache/shaders/shareable"}) {
    if (mkdir(folder, 0777) == 0) (void)chmod(folder, 0777);
  }
  for (const char *name : kNames) {
    std::snprintf(from, sizeof(from), "/app0/shader-seed/%s", name);
    std::snprintf(to, sizeof(to), "/app0/cache/shaders/shareable/%s", name);
    if (stat(from, &status) == 0 && !CopyFile(from, to)) {
      Breadcrumb("title: the shader list could not be copied");
      return;
    }
  }
  const int mark = open(kMark, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (mark >= 0) {
    (void)write(mark, seed, std::strlen(seed));
    (void)close(mark);
    (void)chmod(kMark, 0666);
  }
  Breadcrumb("title: shader list copied");
}

void InitializeTitle() {
  Breadcrumb("title: started");
  (void)ps5_klog_capture_stderr("[thebigs2] ");
  Breadcrumb("title: stderr to klog");
  ps5_fp_ieee();
  {
    // A title may not chdir on the console (EPERM); every path the title
    // opens is absolute under /app0, so only a different failure is news.
    const int rc = chdir("/app0");
    if (rc != 0 && errno != EPERM) {
      char line[96];
      std::snprintf(line, sizeof(line), "title: chdir /app0 failed, errno=%d", errno);
      Breadcrumb(line);
    }
  }
  (void)sceSystemServiceHideSplashScreen();
  Breadcrumb("title: splash hidden");
  // Settings, saves, logs, caches and the game files (src/settings.cpp); HOME points there too for
  // anything that asks.
  setenv("HOME", "/app0", 0);
  ReadEnvFile();
  RecordClock();
  SeedShaders();
}

constexpr int kFatalSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGSYS, SIGABRT, SIGTRAP};

// Before the runtime installs its own handlers (guest MMIO and SEH), and as
// the fallback after them: where the title died, in boot.txt.
void EarlyCrash(int signal, siginfo_t *info, void *context) {
  const auto *uc = static_cast<const ucontext_t *>(context);
  const uintptr_t anchor = reinterpret_cast<uintptr_t>(&Breadcrumb);
  char line[256];
  std::snprintf(line, sizeof(line),
                "CRASH signal=%d code=%d addr=%p rip=0x%lx rsp=0x%lx anchor(Breadcrumb)=0x%lx", signal,
                info ? info->si_code : 0, info ? info->si_addr : nullptr,
                (unsigned long)uc->uc_mcontext.mc_rip, (unsigned long)uc->uc_mcontext.mc_rsp,
                (unsigned long)anchor);
  Breadcrumb(line);
  const auto *stack = reinterpret_cast<const uintptr_t *>(uc->uc_mcontext.mc_rsp);
  int found = 0;
  for (int i = 0; i < 512 && found < 24; ++i) {
    const uintptr_t value = stack[i];
    // Return addresses: this title's code, about 40 MB from near Breadcrumb up.
    if (value >= anchor - 0x200000 && value < anchor + 0x2800000) {
      std::snprintf(line, sizeof(line), "  stack[%d]=0x%lx", i, (unsigned long)value);
      Breadcrumb(line);
      ++found;
    }
  }
  struct sigaction fallback{};
  fallback.sa_handler = SIG_DFL;
  sigaction(signal, &fallback, nullptr);
}

// An uncaught exception ends in abort(); name it first.
[[noreturn]] void Terminate() {
  char line[400];
  const char *what = "no exception";
  const char *type = "";
  if (auto current = std::current_exception()) {
    try {
      std::rethrow_exception(current);
    } catch (const std::exception &e) {
      what = e.what();
      type = typeid(e).name();
    } catch (...) {
      what = "non-std exception";
    }
  }
  std::snprintf(line, sizeof(line), "TERMINATE: uncaught %s: %s", type, what);
  Breadcrumb(line);
  std::abort();
}

} // namespace
} // namespace tb2::ps5

__attribute__((constructor(101))) static void Tb2FirstConstructor() {
  tb2::ps5::Breadcrumb("title loaded: static constructors running");
  std::set_terminate(tb2::ps5::Terminate);
  struct sigaction action{};
  action.sa_sigaction = tb2::ps5::EarlyCrash;
  action.sa_flags = SA_SIGINFO | SA_ONSTACK;
  sigemptyset(&action.sa_mask);
  for (int signal : tb2::ps5::kFatalSignals)
    sigaction(signal, &action, nullptr);
  tb2::ps5::InitializeTitle();
}

// The CRT (PS5_Vulkan's app_crt.cpp) calls this after main returns.
extern "C" void catchReturnFromMain(int status) {
  tb2::ps5::ExitTitle(status);
}

// ps5/link-title.sh links with --wrap=exit --wrap=_exit --wrap=_Exit, so a quit
// from deep inside the runtime (or SDL, or a library) takes the same way out.
extern "C" [[noreturn]] void __wrap_exit(int status) {
  tb2::ps5::ExitTitle(status);
}
extern "C" [[noreturn]] void __wrap__exit(int status) {
  tb2::ps5::ExitTitle(status);
}
extern "C" [[noreturn]] void __wrap__Exit(int status) {
  tb2::ps5::ExitTitle(status);
}

#endif // REX_PLATFORM_PS5
