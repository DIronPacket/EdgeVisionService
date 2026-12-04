#include "elf_abi.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <elf.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace evs {
namespace upgrade {
namespace {

// 读整个文件里的一段。用 pread 而不是 mmap：mmap 一个正在被解包/替换的文件会
// 拿到 SIGBUS（文件被 truncate 时）—— 升级进程正处在「文件随时在变」的现场。
bool ReadAt(int fd, unsigned long long offset, void *buf, size_t size) {
  char *p = static_cast<char *>(buf);
  size_t done = 0;
  while (done < size) {
    const ssize_t n = ::pread(fd, p + done, size - done,
                              static_cast<off_t>(offset + done));
    if (n < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    if (n == 0) return false;  // 提前 EOF：文件比声明的短
    done += static_cast<size_t>(n);
  }
  return true;
}

// 节头表项的安全视图：只保留本文件真正用到的字段。
struct SectionView {
  uint32_t type;
  uint32_t link;
  unsigned long long offset;
  unsigned long long size;
};

}  // namespace

bool ReadElfInfo(const std::string &path, ElfInfo *out, std::string *err) {
  if (out == nullptr) {
    if (err != nullptr) *err = "ElfInfo 输出指针为空";
    return false;
  }
  out->needed.clear();
  out->exports.clear();

  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    if (err != nullptr) *err = "打不开 " + path + ": " + std::strerror(errno);
    return false;
  }

  // fail 只记录原因；真正 close 在函数末尾统一做（不用 goto，也不用 RAII 包装）
  std::string fail_msg;
  bool ok = true;

  struct stat st;
  unsigned long long fsize = 0;
  Elf64_Ehdr eh;
  std::vector<SectionView> sections;
  int dyn_index = -1;
  int dynsym_index = -1;

  if (::fstat(fd, &st) != 0) {
    fail_msg = std::string("fstat 失败: ") + std::strerror(errno);
    ok = false;
  } else if (st.st_size < static_cast<off_t>(sizeof(Elf64_Ehdr))) {
    fail_msg = "文件太小，不是 ELF: " + path;
    ok = false;
  } else {
    fsize = static_cast<unsigned long long>(st.st_size);
    if (!ReadAt(fd, 0, &eh, sizeof(eh))) {
      fail_msg = "读 ELF 头失败: " + path;
      ok = false;
    } else if (std::memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0) {
      fail_msg = "不是 ELF（魔数不符）: " + path;
      ok = false;
    } else if (eh.e_ident[EI_CLASS] != ELFCLASS64) {
      fail_msg = "不是 ELF64（32 位不支持）: " + path;
      ok = false;
    } else if (eh.e_ident[EI_DATA] != ELFDATA2LSB) {
      fail_msg = "不是小端 ELF（大端不支持）: " + path;
      ok = false;
    } else if (eh.e_shentsize != sizeof(Elf64_Shdr) || eh.e_shnum == 0) {
      // strip --strip-section-headers 处理过的库会走到这里：没法静态解析
      // DT_NEEDED。如实报出来，别静默当成「没有依赖」。
      fail_msg = "没有节头表（被 strip 掉节头？）: " + path;
      ok = false;
    } else if (static_cast<unsigned long long>(eh.e_shoff) +
                   static_cast<unsigned long long>(eh.e_shnum) *
                       sizeof(Elf64_Shdr) >
               fsize) {
      fail_msg = "节头表越界（文件被截断或不是 ELF）: " + path;
      ok = false;
    }
  }

  if (ok) {
    sections.resize(eh.e_shnum);
    for (size_t i = 0; i < sections.size(); ++i) {
      Elf64_Shdr sh;
      if (!ReadAt(fd,
                  static_cast<unsigned long long>(eh.e_shoff) +
                      i * sizeof(Elf64_Shdr),
                  &sh, sizeof(sh))) {
        fail_msg = "读节头失败: " + path;
        ok = false;
        break;
      }
      if (static_cast<unsigned long long>(sh.sh_offset) + sh.sh_size > fsize) {
        fail_msg = "节内容越界（文件损坏）: " + path;
        ok = false;
        break;
      }
      SectionView v;
      v.type = sh.sh_type;
      v.link = sh.sh_link;
      v.offset = static_cast<unsigned long long>(sh.sh_offset);
      v.size = sh.sh_size;
      sections[i] = v;
      if (v.type == SHT_DYNAMIC && dyn_index < 0) dyn_index = static_cast<int>(i);
      if (v.type == SHT_DYNSYM && dynsym_index < 0)
        dynsym_index = static_cast<int>(i);
    }
  }


  // 读一段节内容（越界已在上面的循环里挡住）
  auto read_section = [&](int index, std::string *dst) -> bool {
    if (index < 0 || index >= static_cast<int>(sections.size())) return false;
    const SectionView &v = sections[static_cast<size_t>(index)];
    dst->assign(static_cast<size_t>(v.size), '\0');
    if (v.size == 0) return true;
    return ReadAt(fd, v.offset, &(*dst)[0], static_cast<size_t>(v.size));
  };

  // ---- DT_NEEDED：SHT_DYNAMIC + 它 sh_link 指向的字符串表 ----
  if (ok && dyn_index >= 0) {
    std::string dyn;
    std::string strtab;
    if (!read_section(dyn_index, &dyn) ||
        !read_section(sections[static_cast<size_t>(dyn_index)].link, &strtab)) {
      fail_msg = "读 .dynamic / 依赖字符串表失败: " + path;
      ok = false;
    } else {
      const size_t count = dyn.size() / sizeof(Elf64_Dyn);
      for (size_t i = 0; i < count; ++i) {
        Elf64_Dyn d;
        std::memcpy(&d, dyn.data() + i * sizeof(Elf64_Dyn), sizeof(d));
        if (d.d_tag == DT_NULL) break;
        if (d.d_tag != DT_NEEDED) continue;
        const unsigned long long off = d.d_un.d_val;
        if (off >= strtab.size()) continue;  // 越界偏移：忽略（损坏文件不崩）
        const char *name = strtab.c_str() + off;
        const size_t max_len = strtab.size() - static_cast<size_t>(off);
        const size_t len = ::strnlen(name, max_len);
        if (len > 0) out->needed.push_back(std::string(name, len));
      }
    }
  }

  // ---- 导出符号：SHT_DYNSYM 里 st_shndx != SHN_UNDEF 且 GLOBAL/WEAK ----
  if (ok && dynsym_index >= 0) {
    std::string syms;
    std::string strtab;
    if (!read_section(dynsym_index, &syms) ||
        !read_section(sections[static_cast<size_t>(dynsym_index)].link, &strtab)) {
      fail_msg = "读 .dynsym / 符号字符串表失败: " + path;
      ok = false;
    } else {
      const size_t count = syms.size() / sizeof(Elf64_Sym);
      for (size_t i = 0; i < count; ++i) {
        Elf64_Sym sym;
        std::memcpy(&sym, syms.data() + i * sizeof(Elf64_Sym), sizeof(sym));
        if (sym.st_shndx == SHN_UNDEF) continue;  // 未定义 = 引进来，不是导出
        const int bind = ELF64_ST_BIND(sym.st_info);
        if (bind != STB_GLOBAL && bind != STB_WEAK) continue;
        if (sym.st_name >= strtab.size()) continue;
        const char *name = strtab.c_str() + sym.st_name;
        const size_t max_len = strtab.size() - static_cast<size_t>(sym.st_name);
        const size_t len = ::strnlen(name, max_len);
        if (len > 0) out->exports.push_back(std::string(name, len));
      }
    }
  }

  ::close(fd);
  if (!ok) {
    if (err != nullptr) *err = fail_msg;
    return false;
  }
  std::sort(out->exports.begin(), out->exports.end());
  out->exports.erase(std::unique(out->exports.begin(), out->exports.end()),
                     out->exports.end());
  return true;
}

bool ReadElfNeeded(const std::string &path, std::vector<std::string> *needed,
                   std::string *err) {
  if (needed == nullptr) {
    if (err != nullptr) *err = "needed 输出指针为空";
    return false;
  }
  ElfInfo info;
  if (!ReadElfInfo(path, &info, err)) return false;
  *needed = info.needed;
  return true;
}

bool ReadElfExports(const std::string &path, std::vector<std::string> *exports,
                    std::string *err) {
  if (exports == nullptr) {
    if (err != nullptr) *err = "exports 输出指针为空";
    return false;
  }
  ElfInfo info;
  if (!ReadElfInfo(path, &info, err)) return false;
  *exports = info.exports;
  return true;
}

}  // namespace upgrade
}  // namespace evs
