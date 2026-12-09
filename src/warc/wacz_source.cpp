#include "warc/wacz_source.hpp"

#include <absl/strings/ascii.h>
#include <absl/strings/match.h>
#include <algorithm>
#include <jsoncons/json.hpp>
#include <miniz.h>
#include <stdexcept>

namespace xsel::warc {

namespace {

bool is_warc_entry_name(std::string_view name) {
  if (!absl::StartsWith(name, "archive/")) {
    return false;
  }
  return absl::EndsWithIgnoreCase(name, ".warc") ||
         absl::EndsWithIgnoreCase(name, ".warc.gz") ||
         absl::EndsWithIgnoreCase(name, ".warc.zst");
}

class ZipEntryByteSource final : public ByteSource {
public:
  ZipEntryByteSource(mz_zip_archive *zip, mz_uint file_index) : zip_(zip) {
    iter_ = mz_zip_reader_extract_iter_new(zip_, file_index, 0);
    if (!iter_) {
      throw std::runtime_error("Failed to open WACZ archive entry for reading");
    }
  }

  ~ZipEntryByteSource() override {
    if (iter_) {
      mz_zip_reader_extract_iter_free(iter_);
    }
  }

  ZipEntryByteSource(const ZipEntryByteSource &) = delete;
  ZipEntryByteSource &operator=(const ZipEntryByteSource &) = delete;

  size_t read(char *dst, size_t max_bytes) override {
    if (eof_ || max_bytes == 0) {
      return 0;
    }
    const size_t n = mz_zip_reader_extract_iter_read(iter_, dst, max_bytes);
    if (n == 0) {
      const mz_zip_error err = mz_zip_get_last_error(zip_);
      if (err != MZ_ZIP_NO_ERROR) {
        throw std::runtime_error(
            std::string("WACZ zip entry decompression error: ") +
            mz_zip_get_error_string(err));
      }
      eof_ = true;
    }
    return n;
  }

  [[nodiscard]] bool eof() const override { return eof_; }

private:
  mz_zip_archive *zip_ = nullptr;
  mz_zip_reader_extract_iter_state *iter_ = nullptr;
  bool eof_ = false;
};

} // namespace

SingleByteSourceSequence::SingleByteSourceSequence(
    std::unique_ptr<ByteSource> source)
    : source_(std::move(source)) {}

std::unique_ptr<ByteSource> SingleByteSourceSequence::next_source() {
  return std::move(source_);
}

struct WaczArchive::Impl {
  std::string backing_mem;
  mz_zip_archive zip{};
  bool zip_open = false;
  WaczMetadata meta;
  std::vector<mz_uint> entry_indices;
  size_t next_idx = 0;

  ~Impl() {
    if (zip_open) {
      mz_zip_reader_end(&zip);
    }
  }

  void index_archive() {
    const mz_uint num_files = mz_zip_reader_get_num_files(&zip);
    std::vector<std::pair<std::string, mz_uint>> discovered;

    for (mz_uint i = 0; i < num_files; ++i) {
      mz_zip_archive_file_stat st{};
      if (!mz_zip_reader_file_stat(&zip, i, &st)) {
        throw std::runtime_error("Corrupt WACZ ZIP entry");
      }
      if (st.m_is_directory) {
        continue;
      }
      const std::string name(st.m_filename);
      if (name == "datapackage.json") {
        size_t sz = 0;
        void *p = mz_zip_reader_extract_to_heap(&zip, i, &sz, 0);
        if (p) {
          meta.raw_datapackage_json.assign(static_cast<const char *>(p), sz);
          mz_free(p);
        }
      } else if (is_warc_entry_name(name)) {
        discovered.emplace_back(name, i);
      }
    }

    if (!meta.raw_datapackage_json.empty()) {
      try {
        const jsoncons::json dp =
            jsoncons::json::parse(meta.raw_datapackage_json);
        if (dp.is_object()) {
          auto get_str = [&dp](std::string_view key) -> std::string {
            auto it = dp.find(key);
            if (it != dp.object_range().end() && it->value().is_string()) {
              return it->value().as_string();
            }
            return {};
          };
          meta.title = get_str("title");
          meta.desc = get_str("desc");
          meta.created = get_str("created");
          meta.software = get_str("software");
        }
      } catch (...) {
        // Non-fatal: datapackage.json may be partial or non-standard.
      }
    }

    std::sort(discovered.begin(), discovered.end(),
              [](const auto &a, const auto &b) { return a.first < b.first; });

    for (auto &[name, idx] : discovered) {
      meta.archive_entries.push_back(std::move(name));
      entry_indices.push_back(idx);
    }
  }
};

WaczArchive::WaczArchive(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}

WaczArchive::~WaczArchive() = default;

std::unique_ptr<WaczArchive> WaczArchive::from_file(const std::string &path) {
  auto impl = std::make_unique<Impl>();
  if (!mz_zip_reader_init_file(&impl->zip, path.c_str(), 0)) {
    throw std::runtime_error("Cannot open WACZ ZIP file: " + path);
  }
  impl->zip_open = true;
  impl->index_archive();
  return std::unique_ptr<WaczArchive>(new WaczArchive(std::move(impl)));
}

std::unique_ptr<WaczArchive> WaczArchive::from_memory(std::string zip_bytes) {
  auto impl = std::make_unique<Impl>();
  impl->backing_mem = std::move(zip_bytes);
  if (!mz_zip_reader_init_mem(&impl->zip, impl->backing_mem.data(),
                              impl->backing_mem.size(), 0)) {
    throw std::runtime_error("Invalid WACZ ZIP bytes");
  }
  impl->zip_open = true;
  impl->index_archive();
  return std::unique_ptr<WaczArchive>(new WaczArchive(std::move(impl)));
}

std::unique_ptr<ByteSource> WaczArchive::next_source() {
  if (!impl_ || impl_->next_idx >= impl_->entry_indices.size()) {
    return nullptr;
  }
  const mz_uint file_idx = impl_->entry_indices[impl_->next_idx++];
  return std::make_unique<ZipEntryByteSource>(&impl_->zip, file_idx);
}

std::optional<WaczMetadata> WaczArchive::wacz_metadata() const {
  if (!impl_) {
    return std::nullopt;
  }
  return impl_->meta;
}

} // namespace xsel::warc
