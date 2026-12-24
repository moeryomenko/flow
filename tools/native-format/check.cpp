#include "check.hpp"

#include "compile-database.hpp"
#include "context-select.hpp"
#include "index.hpp"
#include "runtime.hpp"
#include "sandbox.hpp"
#include "snapshot.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <set>
#include <system_error>
#include <utility>

namespace flow::format {
namespace {
namespace fs = std::filesystem;

class scratch_directory {
public:
  explicit scratch_directory(fs::path const &parent) {
    auto pattern = (parent / "check-XXXXXX").string();
    std::vector<char> writable(pattern.begin(), pattern.end());
    writable.push_back('\0');
    auto *created = mkdtemp(writable.data());
    if (!created)
      throw std::system_error(errno, std::generic_category(),
                              "create formatter scratch");
    path_ = created;
  }
  scratch_directory(scratch_directory const &) = delete;
  scratch_directory &operator=(scratch_directory const &) = delete;
  ~scratch_directory() {
    std::error_code ignored;
    fs::remove_all(path_, ignored);
  }
  [[nodiscard]] auto path() const noexcept -> fs::path const & { return path_; }

private:
  fs::path path_;
};

auto source_path(fs::path const &path) -> bool {
  auto const suffix = path.extension();

  return suffix == ".c" || suffix == ".cpp" || suffix == ".h" ||
         suffix == ".hpp";
}

auto valid_relative(fs::path const &path) -> bool {
  return !path.empty() && path != "." && !path.is_absolute() &&
         path.native().find('\0') == std::string::npos &&
         path.lexically_normal() == path && *path.begin() != "..";
}
} // namespace

namespace {

auto process_sources(check_options const &options, git_runner const &git,
                     formatter_runner const &run, fs::path const *journal,
                     publish_hooks const &hooks)
    -> std::expected<check_result, std::string> {
  if (options.staged && (options.recipe_include || options.allow_wsl_only))
    return std::unexpected{"staged check requires strict default context"};

  if (!options.root.is_absolute() || !options.scratch.is_absolute() ||
      !options.formatter.is_absolute() || options.build_directories.empty())
    return std::unexpected{"invalid native check inputs"};

  std::array args{std::string{"ls-files"}, std::string{"-z"}};

  auto listing = git(args, {});
  if (!listing)
    return std::unexpected{"cannot list tracked inputs: " + listing.error()};

  auto parsed = parse_paths(*listing);
  if (!parsed)
    return std::unexpected{parsed.error()};

  std::set<fs::path> tracked;

  for (auto const &name : *parsed) {
    fs::path path{name};
    if (!valid_relative(path))
      return std::unexpected{"invalid tracked input: " + name};

    tracked.insert(std::move(path));
  }

  std::optional<staged_snapshot> index_snapshot;

  std::vector<staged_file> changed_staged;

  std::set<fs::path> paths(options.paths.begin(), options.paths.end());
  if (options.staged) {
    if (!paths.empty() || journal)
      return std::unexpected{
          "staged check does not accept paths or write mode"};

    auto changed = read_staged(git);
    if (!changed)
      return std::unexpected{changed.error()};

    changed_staged = std::move(*changed);
    for (auto const &file : changed_staged)
      if (source_path(file.path))
        paths.emplace(file.path);

    if (paths.empty())
      return check_result{0, {}};

    auto indexed = read_staged_snapshot(git);
    if (!indexed)
      return std::unexpected{indexed.error()};
    for (auto const &file : changed_staged) {
      auto found =
          std::ranges::find_if(indexed->files, [&](auto const &candidate) {
            return candidate.path == file.path;
          });
      if (found == indexed->files.end() || found->contents != file.contents ||
          found->executable != file.executable)
        return std::unexpected{"index changed while preparing staged check"};
    }

    index_snapshot = std::move(*indexed);
  } else if (paths.empty())
    for (auto const &path : tracked)
      if (source_path(path))
        paths.insert(path);

  for (auto const &path : paths)
    if (!valid_relative(path) || !tracked.contains(path) || !source_path(path))
      return std::unexpected{"not a tracked C/C++ file: " + path.string()};

  scratch_directory temp{options.scratch};
  auto const sources = temp.path() / "sources";
  auto const runtime = temp.path() / "runtime";
  auto const database = temp.path() / "database";

  fs::create_directory(sources);

  fs::create_directory(database);

  source_snapshot snapshot{options.root, sources};

  if (index_snapshot) {
    for (auto const &file : index_snapshot->files) {
      auto copied =
          snapshot.capture_index(file.path, file.contents, file.executable);
      if (!copied)
        return std::unexpected{copied.error()};
    }
  } else {
    for (auto const &path : tracked) {
      if (source_path(path) || path.filename() == ".clang-format" ||
          path.filename() == ".clang-wsl") {
        auto copied = snapshot.copy(path);
        if (!copied)
          return std::unexpected{copied.error()};
      }
    }
  }

  fs::path const manifest_path{"tools/format-toolchain.json"};
  if (index_snapshot && !snapshot.is_index(manifest_path))
    return std::unexpected{"staged formatter manifest missing"};

  auto manifest = read_runtime_manifest(
      (index_snapshot ? sources : options.root) / manifest_path);
  if (!manifest)
    return std::unexpected{manifest.error()};

  auto projected = project_runtime(*manifest, options.formatter, runtime,
                                   "/var/lib/pacman/local");
  if (!projected)
    return std::unexpected{projected.error()};

  std::optional<std::string> recipe;

  fs::path recipe_path{"build/format/format-recipes"};

  std::error_code error;

  if (options.recipe_include) {
    auto const input = options.root / *options.recipe_include;

    auto const normalized = input.lexically_normal();

    auto const resolved = fs::canonical(input, error);
    if (error || resolved != normalized)
      return std::unexpected{"invalid or symlinked recipe directory"};

    recipe_path = resolved.lexically_relative(options.root);
  }

  if (!valid_relative(recipe_path))
    return std::unexpected{"invalid recipe directory"};
  if (options.recipe_include ||
      (fs::is_directory(options.root / recipe_path, error) && !error)) {
    auto copied = snapshot.tree(recipe_path);
    if (!copied)
      return std::unexpected{copied.error()};

    recipe = (fs::path{"/src"} / recipe_path).string();
  } else if (error && error != std::errc::no_such_file_or_directory)
    return std::unexpected{"cannot inspect recipe directory: " +
                           error.message()};

  auto entries =
      load_compile_databases(options.build_directories, snapshot, *manifest);
  if (!entries)
    return std::unexpected{entries.error()};

  std::set<std::string> known;

  nlohmann::json output = nlohmann::json::array();

  for (auto const &entry : *entries) {
    known.insert(entry.file);
    output.push_back({{"file", entry.file},
                      {"directory", entry.directory},
                      {"arguments", entry.arguments}});
  }

  std::ofstream database_file(database / "compile_commands.json",
                              std::ios::binary);
  database_file << output;

  database_file.close();
  if (!database_file)
    return std::unexpected{"cannot write normalized compilation database"};

  for (auto const &[header, tu] : options.header_tus) {
    if (!valid_relative(header) || !valid_relative(tu) ||
        !tracked.contains(header) || !tracked.contains(tu) ||
        (header.extension() != ".h" && header.extension() != ".hpp") ||
        (tu.extension() != ".c" && tu.extension() != ".cpp") ||
        !known.contains((fs::path{"/src"} / tu).string()))
      return std::unexpected{"invalid header translation unit mapping: " +
                             header.string()};
  }

  auto base = sandbox_command(runtime, sources, database, "/src");
  if (!base)
    return std::unexpected{base.error()};

  sandbox_runner version_runner =
      [&](auto command) -> std::expected<std::string, std::string> {
    auto result = run(command, {});
    if (!result)
      return std::unexpected{result.error()};
    if (options.diagnostics && !result->diagnostics.empty())
      options.diagnostics(result->diagnostics);

    return std::move(result->output);
  };

  auto version = verify_formatter_version(*base, *manifest, version_runner);
  if (!version)
    return std::unexpected{version.error()};

  std::map<std::string, source_context> contexts;

  std::map<std::string, std::string> originals;

  for (auto const &path : paths) {
    auto context = select_context(path, known, recipe, options.header_tus);
    if (!context)
      return std::unexpected{context.error()};

    contexts.emplace(path.string(), std::move(*context));

    auto contents = snapshot.content(path);
    if (!contents)
      return std::unexpected{contents.error()};

    originals.emplace(path.string(), *contents);
  }

  snapshot_update update =
      [&](auto const &values) -> std::expected<void, std::string> {
    std::map<fs::path, std::string> replacements;
    for (auto const &[name, value] : values)
      replacements.emplace(name, value);

    return snapshot.replace(replacements);
  };

  auto formatted =
      format_twice(*base, contexts, originals, run, update, options.jobs,
                   options.diagnostics, options.allow_wsl_only);
  if (!formatted)
    return std::unexpected{formatted.error()};

  auto stable = snapshot.verify();
  if (!stable)
    return std::unexpected{stable.error()};

  if (index_snapshot) {
    std::array index_args{std::string{"ls-files"}, std::string{"--stage"},
                          std::string{"-z"}};

    auto current_index = git(index_args, {});
    if (!current_index)
      return std::unexpected{current_index.error()};
    if (*current_index != index_snapshot->index)
      return std::unexpected{"index changed during staged check"};

    auto changed = read_staged(git);
    if (!changed)
      return std::unexpected{changed.error()};
    if (changed->size() != changed_staged.size())
      return std::unexpected{"staged paths changed during check"};
    for (std::size_t i = 0; i < changed->size(); ++i)
      if ((*changed)[i].path != changed_staged[i].path ||
          (*changed)[i].contents != changed_staged[i].contents ||
          (*changed)[i].executable != changed_staged[i].executable)
        return std::unexpected{"staged contents changed during check"};

    auto final_index = git(index_args, {});
    if (!final_index)
      return std::unexpected{final_index.error()};
    if (*final_index != index_snapshot->index)
      return std::unexpected{"index changed during staged check"};
  }

  if (journal) {
    auto published = publish_sources(snapshot, *formatted, *journal, hooks);
    if (!published)
      return std::unexpected{published.error()};
  }

  std::vector<std::string> dirty;

  for (auto const &[path, value] : *formatted)
    if (originals.at(path) != value)
      dirty.push_back(path);

  return check_result{paths.size(), std::move(dirty)};
}
} // namespace

auto check_sources(check_options const &options, git_runner const &git,
                   formatter_runner const &run)
    -> std::expected<check_result, std::string> {
  return process_sources(options, git, run, nullptr, {});
}

auto write_sources(check_options const &options, git_runner const &git,
                   formatter_runner const &run, fs::path const &journal,
                   publish_hooks const &hooks)
    -> std::expected<check_result, std::string> {
  return process_sources(options, git, run, &journal, hooks);
}

} // namespace flow::format
