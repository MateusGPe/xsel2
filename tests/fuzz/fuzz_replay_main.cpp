#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

namespace {

int run_file(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  if (!in) {
    std::fprintf(stderr, "fuzz_replay: failed to open %s\n",
                 path.string().c_str());
    return 1;
  }
  const std::streamsize sz = in.tellg();
  if (sz < 0) {
    std::fprintf(stderr, "fuzz_replay: failed to stat %s\n",
                 path.string().c_str());
    return 1;
  }
  std::vector<uint8_t> buf(static_cast<size_t>(sz));
  in.seekg(0, std::ios::beg);
  if (sz > 0 && !in.read(reinterpret_cast<char *>(buf.data()), sz)) {
    std::fprintf(stderr, "fuzz_replay: failed to read %s\n",
                 path.string().c_str());
    return 1;
  }
  LLVMFuzzerTestOneInput(buf.empty() ? nullptr : buf.data(), buf.size());
  return 0;
}

} // namespace

int main(int argc, char **argv) {
  namespace fs = std::filesystem;
  if (argc < 2) {
    std::fprintf(stderr, "Usage: %s <file_or_dir>...\n", argv[0]);
    return 2;
  }

  size_t executed = 0;
  for (int i = 1; i < argc; ++i) {
    const fs::path p(argv[i]);
    std::error_code ec;
    if (fs::is_directory(p, ec)) {
      std::vector<fs::path> entries;
      for (const auto &entry : fs::directory_iterator(p, ec)) {
        if (entry.is_regular_file(ec)) {
          entries.push_back(entry.path());
        }
      }
      // Deterministic traversal order across filesystems.
      for (size_t a = 0; a < entries.size(); ++a) {
        for (size_t b = a + 1; b < entries.size(); ++b) {
          if (entries[b].string() < entries[a].string()) {
            std::swap(entries[a], entries[b]);
          }
        }
      }
      for (const auto &f : entries) {
        if (run_file(f) != 0) {
          return 1;
        }
        ++executed;
      }
    } else if (fs::is_regular_file(p, ec)) {
      if (run_file(p) != 0) {
        return 1;
      }
      ++executed;
    } else {
      std::fprintf(stderr, "fuzz_replay: missing path %s\n",
                   p.string().c_str());
      return 1;
    }
  }

  if (executed == 0) {
    std::fprintf(stderr, "fuzz_replay: no corpus files found\n");
    return 1;
  }
  std::printf("fuzz_replay: executed %zu inputs cleanly\n", executed);
  return 0;
}
