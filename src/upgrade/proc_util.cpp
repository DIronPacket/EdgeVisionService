#include "proc_util.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace evs {
namespace upgrade {

long long MonoMs() {
  struct timespec ts;
  if (::clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
  return static_cast<long long>(ts.tv_sec) * 1000LL +
         static_cast<long long>(ts.tv_nsec) / 1000000LL;
}

bool IsExecutable(const std::string &path) {
  return !path.empty() && ::access(path.c_str(), X_OK) == 0;
}

std::string FindInPath(const std::string &name) {
  if (name.empty()) return std::string();
  if (name.find('/') != std::string::npos)
    return IsExecutable(name) ? name : std::string();

  const char *env = ::getenv("PATH");
  if (env == nullptr) env = "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
  const std::string path(env);
  size_t begin = 0;
  while (begin <= path.size()) {
    size_t end = path.find(':', begin);
    if (end == std::string::npos) end = path.size();
    const std::string dir = path.substr(begin, end - begin);
    if (!dir.empty()) {
      const std::string full = dir + "/" + name;
      if (IsExecutable(full)) return full;
    }
    if (end == path.size()) break;
    begin = end + 1;
  }
  return std::string();
}

ProcResult RunProcess(const std::vector<std::string> &argv, int timeout_ms,
                      size_t capture_max_bytes) {
  ProcResult r;
  if (argv.empty() || argv[0].empty()) {
    r.out = "RunProcess: argv 为空";
    return r;
  }

  int fds[2] = {-1, -1};
  if (::pipe(fds) != 0) {
    r.out = std::string("pipe 失败: ") + std::strerror(errno);
    return r;
  }

  const pid_t pid = ::fork();
  if (pid < 0) {
    ::close(fds[0]);
    ::close(fds[1]);
    r.out = std::string("fork 失败: ") + std::strerror(errno);
    return r;
  }

  if (pid == 0) {
    // ---- 子进程：绝不返回，也绝不 throw（异常会走 std::terminate 留 core）----
    ::close(fds[0]);
    // 独立进程组：超时时可以整组杀掉（systemctl 会 fork 出 helper）
    ::setpgid(0, 0);
    ::dup2(fds[1], STDOUT_FILENO);
    ::dup2(fds[1], STDERR_FILENO);
    if (fds[1] != STDOUT_FILENO && fds[1] != STDERR_FILENO) ::close(fds[1]);

    std::vector<char *> cargv;
    cargv.reserve(argv.size() + 1);
    for (size_t i = 0; i < argv.size(); ++i)
      cargv.push_back(const_cast<char *>(argv[i].c_str()));
    cargv.push_back(nullptr);
    ::execvp(cargv[0], &cargv[0]);
    ::_exit(127);  // 只有 exec 失败才会到这里
  }

  r.started = true;
  ::close(fds[1]);
  const int flags = ::fcntl(fds[0], F_GETFL, 0);
  if (flags >= 0) ::fcntl(fds[0], F_SETFL, flags | O_NONBLOCK);

  const long long deadline = (timeout_ms > 0) ? (MonoMs() + timeout_ms) : 0;
  bool eof = false;
  char buf[4096];
  while (!eof) {
    ssize_t n = ::read(fds[0], buf, sizeof(buf));
    if (n > 0) {
      if (r.out.size() < capture_max_bytes) {
        const size_t room = capture_max_bytes - r.out.size();
        const size_t take = (static_cast<size_t>(n) < room) ? static_cast<size_t>(n) : room;
        r.out.append(buf, take);
      }
      continue;
    }
    if (n == 0) {
      eof = true;
      break;
    }
    if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) break;

    int wait_ms = 200;
    if (deadline > 0) {
      const long long left = deadline - MonoMs();
      if (left <= 0) {
        r.timed_out = true;
        break;
      }
      if (left < wait_ms) wait_ms = static_cast<int>(left);
    }
    struct pollfd pfd;
    pfd.fd = fds[0];
    pfd.events = POLLIN;
    pfd.revents = 0;
    const int prc = ::poll(&pfd, 1, wait_ms);
    if (prc < 0 && errno != EINTR) break;
  }
  ::close(fds[0]);

  if (r.timed_out) {
    ::kill(-pid, SIGTERM);
    ::kill(pid, SIGTERM);
  }

  int status = 0;
  const long long reap_deadline = MonoMs() + 2000;
  for (;;) {
    const pid_t w = ::waitpid(pid, &status, WNOHANG);
    if (w == pid) break;
    if (w < 0) {
      status = 0;
      break;
    }
    if (MonoMs() >= reap_deadline) {
      ::kill(-pid, SIGKILL);
      ::kill(pid, SIGKILL);
      while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
      }
      break;
    }
    ::usleep(10 * 1000);
  }

  if (WIFEXITED(status)) {
    r.exit_code = WEXITSTATUS(status);
  } else if (WIFSIGNALED(status)) {
    r.exit_code = -1;
    r.term_signal = WTERMSIG(status);
  }
  return r;
}

}  // namespace upgrade
}  // namespace evs
