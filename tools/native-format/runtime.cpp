#include "runtime.hpp"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <fstream>
#include <memory>
#include <sstream>
#include <string_view>
#include <system_error>
#include <utility>

namespace flow::format {
namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

auto valid_digest(std::string_view text) -> bool {
  return text.size() == 64 && std::ranges::all_of(text, [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

auto safe_absolute(fs::path const &path) -> bool {
  return path.native().find('\0') == std::string::npos && path.is_absolute() &&
         path != path.root_path() && path.lexically_normal() == path;
}

auto inside(fs::path const &path, fs::path const &root) -> bool {
  auto const relative = path.lexically_relative(root);

  return !relative.empty() && !relative.is_absolute() &&
         *relative.begin() != "..";
}

auto validate_manifest(runtime_manifest const &result)
    -> std::expected<void, std::string> {
  if (!valid_digest(result.formatter_digest) ||
      result.clang_wsl_version.empty() || result.llvm_version.empty() ||
      result.external_roots.empty() || result.compilers.empty() ||
      result.system_files.empty() || result.header_packages.empty())
    return std::unexpected{"invalid formatter manifest values"};

  for (auto const &root : result.external_roots)
    if (!safe_absolute(root) || !inside(root, "/usr"))
      return std::unexpected{"unsafe external root: " + root.string()};

  for (auto const &compiler : result.compilers)
    if (!safe_absolute(compiler) || !inside(compiler, "/usr"))
      return std::unexpected{"unsafe compiler path: " + compiler.string()};

  for (auto const &[name, digest] : result.system_files)
    if (!safe_absolute(name) || !inside(name, "/usr") || !valid_digest(digest))
      return std::unexpected{"invalid system file pin: " + name};

  for (auto const &[name, digest] : result.header_packages)
    if (name.empty() || name == "." || name == ".." ||
        name.find('/') != std::string::npos ||
        name.find('\0') != std::string::npos || !valid_digest(digest))
      return std::unexpected{"invalid package pin: " + name};

  return {};
}

class sha256 {
public:
  sha256() : context_(EVP_MD_CTX_new(), EVP_MD_CTX_free) {}
  auto start() -> bool {
    return context_ &&
           EVP_DigestInit_ex(context_.get(), EVP_sha256(), nullptr) == 1;
  }

  auto add(char const *bytes, std::size_t count) -> bool {
    return EVP_DigestUpdate(context_.get(), bytes, count) == 1;
  }

  auto finish() -> std::expected<std::string, std::string> {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int length = 0;
    if (EVP_DigestFinal_ex(context_.get(), digest.data(), &length) != 1 ||
        length != 32)
      return std::unexpected{"cannot finalize SHA-256"};

    static constexpr char hex[] = "0123456789abcdef";

    std::string result;

    result.reserve(static_cast<std::size_t>(length) * 2);
    for (unsigned int i = 0; i < length; ++i) {
      auto const value = static_cast<unsigned int>(digest[i]);
      result.push_back(hex[value >> 4U]);
      result.push_back(hex[value & 15U]);
    }

    return result;
  }

private:
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context_;
};

auto copy_verified(fs::path const &source, fs::path const &target,
                   std::string const &expected, bool executable)
    -> std::expected<void, std::string> {
  std::ifstream input(source, std::ios::binary);
  if (!input)
    return std::unexpected{"cannot read toolchain file: " + source.string()};

  std::error_code error;

  fs::create_directories(target.parent_path(), error);
  if (error)
    return std::unexpected{"cannot create runtime directory: " +
                           error.message()};

  std::ofstream output(target, std::ios::binary | std::ios::trunc);
  if (!output)
    return std::unexpected{"cannot create runtime file: " + target.string()};

  sha256 hash;
  if (!hash.start())
    return std::unexpected{"cannot initialize SHA-256"};

  std::array<char, 65536> buffer{};
  while (input) {
    input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));

    auto const count = input.gcount();
    if (count > 0) {
      output.write(buffer.data(), count);
      if (!output || !hash.add(buffer.data(), static_cast<std::size_t>(count)))
        return std::unexpected{"cannot copy toolchain file: " +
                               source.string()};
    }
  }
  if (!input.eof())
    return std::unexpected{"cannot read toolchain file: " + source.string()};

  output.close();
  if (!output)
    return std::unexpected{"cannot finish runtime file: " + target.string()};

  auto actual = hash.finish();
  if (!actual)
    return std::unexpected{actual.error()};
  if (*actual != expected)
    return std::unexpected{"toolchain digest mismatch: " + source.string()};

  if (executable) {
    fs::permissions(target, fs::perms::owner_read | fs::perms::owner_exec,
                    fs::perm_options::replace, error);
    if (error)
      return std::unexpected{"cannot set runtime executable mode: " +
                             error.message()};
  }

  return {};
}

auto read_gzip(fs::path const &path)
    -> std::expected<std::string, std::string> {
  std::unique_ptr<gzFile_s, decltype(&gzclose)> file{gzopen(path.c_str(), "rb"),
                                                     gzclose};
  if (!file)
    return std::unexpected{"cannot open package inventory: " + path.string()};

  std::string result;

  std::array<char, 65536> buffer{};

  constexpr std::size_t limit = std::size_t{256} * 1024 * 1024;

  for (;;) {
    auto const count = gzread(file.get(), buffer.data(),
                              static_cast<unsigned int>(buffer.size()));
    if (count < 0)
      return std::unexpected{"cannot read package inventory: " + path.string()};
    if (count == 0)
      break;

    auto const amount = static_cast<std::size_t>(count);
    if (amount > limit - result.size())
      return std::unexpected{"package inventory exceeds size limit: " +
                             path.string()};

    result.append(buffer.data(), amount);
  }

  if (gzclose(file.release()) != Z_OK)
    return std::unexpected{"cannot finish package inventory: " + path.string()};
  return result;
}

auto package_files(std::string const &text, std::vector<fs::path> const &roots)
    -> std::expected<std::map<std::string, std::string>, std::string> {
  std::map<std::string, std::string> files;

  std::istringstream lines{text};

  std::string line;
  while (std::getline(lines, line)) {
    std::istringstream fields{line};

    std::string name;

    fields >> name;
    if (!name.starts_with("./"))
      continue;

    fs::path const path{"/" + name.substr(2)};
    if (!safe_absolute(path))
      return std::unexpected{"unsafe package inventory path: " + path.string()};
    if (!std::ranges::any_of(
            roots, [&](auto const &root) { return inside(path, root); }))
      continue;

    std::string field;
    while (fields >> field) {
      constexpr std::string_view prefix = "sha256digest=";
      if (field.starts_with(prefix)) {
        auto digest = field.substr(prefix.size());
        if (!valid_digest(digest))
          return std::unexpected{"invalid package file digest: " +
                                 path.string()};

        files.insert_or_assign(path.string(), std::move(digest));
      }
    }
  }

  return files;
}

auto verify_package(std::string const &name, std::string_view expected,
                    std::vector<fs::path> const &roots,
                    fs::path const &mtree_root, fs::path const &runtime)
    -> std::expected<void, std::string> {
  auto contents = read_gzip(mtree_root / name / "mtree");
  if (!contents)
    return std::unexpected{contents.error()};

  auto files = package_files(*contents, roots);
  if (!files)
    return std::unexpected{files.error()};

  sha256 hash;
  if (!hash.start())
    return std::unexpected{"cannot initialize SHA-256"};
  for (auto const &[path, digest] : *files) {
    if (!hash.add(path.data(), path.size()) || !hash.add("\0", 1) ||
        !hash.add(digest.data(), digest.size()) || !hash.add("\n", 1))
      return std::unexpected{"cannot hash package inventory"};
  }

  auto actual = hash.finish();
  if (!actual)
    return std::unexpected{actual.error()};
  if (*actual != expected)
    return std::unexpected{"toolchain header inventory mismatch: " + name};

  for (auto const &[path, digest] : *files) {
    fs::path const source{path};

    auto copied =
        copy_verified(source, runtime / source.relative_path(), digest, false);
    if (!copied)
      return copied;
  }

  return {};
}

class rollback_directory {
public:
  explicit rollback_directory(fs::path path) : path_(std::move(path)) {}
  rollback_directory(rollback_directory const &) = delete;
  rollback_directory &operator=(rollback_directory const &) = delete;
  ~rollback_directory() {
    if (!committed_) {
      std::error_code ignored;
      fs::remove_all(path_, ignored);
    }
  }
  void commit() noexcept { committed_ = true; }

private:
  fs::path path_;
  bool committed_ = false;
};

} // namespace

auto read_runtime_manifest(fs::path const &path)
    -> std::expected<runtime_manifest, std::string> {
  try {
    std::ifstream input(path, std::ios::binary);
    if (!input)
      return std::unexpected{"cannot read formatter manifest: " +
                             path.string()};

    constexpr std::size_t manifest_limit = std::size_t{4} * 1024 * 1024;
    std::string text(manifest_limit + 1, '\0');
    input.read(text.data(), static_cast<std::streamsize>(text.size()));

    text.resize(static_cast<std::size_t>(input.gcount()));
    if (text.size() > manifest_limit || input.bad())
      return std::unexpected{"cannot read bounded formatter manifest"};

    auto const data = json::parse(text);

    runtime_manifest result;

    result.formatter_digest = data.at("formatter_sha256").get<std::string>();
    result.clang_wsl_version = data.at("clang_wsl").get<std::string>();
    result.llvm_version = data.at("llvm").get<std::string>();
    result.system_files =
        data.at("system_files").get<std::map<std::string, std::string>>();

    result.header_packages = data.at("system_header_packages")
                                 .get<std::map<std::string, std::string>>();
    if (!data.at("external_roots").is_array() ||
        !data.at("compilers").is_array())
      return std::unexpected{"invalid formatter manifest arrays"};
    for (auto const &root : data.at("external_roots"))
      result.external_roots.emplace_back(root.get<std::string>());
    for (auto const &compiler : data.at("compilers"))
      result.compilers.emplace_back(compiler.get<std::string>());

    auto valid = validate_manifest(result);
    if (!valid)
      return std::unexpected{valid.error()};

    return result;
  } catch (json::exception const &error) {
    return std::unexpected{"invalid formatter manifest: " +
                           std::string{error.what()}};
  } catch (fs::filesystem_error const &error) {
    return std::unexpected{"invalid formatter manifest path: " +
                           std::string{error.what()}};
  }
}

auto project_runtime(runtime_manifest const &manifest,
                     fs::path const &formatter, fs::path const &runtime,
                     fs::path const &mtree_root)
    -> std::expected<void, std::string> {
  auto valid = validate_manifest(manifest);
  if (!valid)
    return valid;

  std::error_code error;
  if (!fs::create_directory(runtime, error))
    return std::unexpected{"cannot create fresh runtime directory: " +
                           (error ? error.message() : runtime.string())};

  rollback_directory rollback{runtime};

  auto executable = copy_verified(formatter, runtime / "formatter",
                                  manifest.formatter_digest, true);
  if (!executable)
    return executable;

  for (auto const &[name, digest] : manifest.system_files) {
    fs::path const source{name};
    auto const executable_mode =
        name == "/usr/lib/ld-linux-x86-64.so.2" || name == "/usr/bin/clang-23";

    auto copied = copy_verified(source, runtime / source.relative_path(),
                                digest, executable_mode);
    if (!copied)
      return copied;
  }

  fs::create_symlink("clang-23", runtime / "usr/bin/clang", error);
  if (error)
    return std::unexpected{"cannot create clang link: " + error.message()};

  fs::create_symlink("clang-23", runtime / "usr/bin/clang++", error);
  if (error)
    return std::unexpected{"cannot create clang++ link: " + error.message()};

  for (auto const &[name, digest] : manifest.header_packages) {
    auto verified = verify_package(name, digest, manifest.external_roots,
                                   mtree_root, runtime);
    if (!verified)
      return verified;
  }

  rollback.commit();

  return {};
}

} // namespace flow::format
