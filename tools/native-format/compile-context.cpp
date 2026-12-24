#include "compile-context.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <system_error>

namespace flow::format {
namespace {
namespace fs = std::filesystem;
using namespace std::literals;

constexpr std::array path_flags{
    "-I"sv,       "-isystem"sv,  "-iquote"sv,   "-idirafter"sv,    "-include"sv,
    "-imacros"sv, "-isysroot"sv, "--sysroot"sv, "-resource-dir"sv, "-o"sv,
    "-MF"sv,      "-MJ"sv};
constexpr std::array directory_flags{
    "-I"sv,        "-isystem"sv,  "-iquote"sv,      "-idirafter"sv,
    "-isysroot"sv, "--sysroot"sv, "-resource-dir"sv};
constexpr std::array value_flags{"-D"sv,       "-U"sv,   "-x"sv,  "-target"sv,
                                 "--target"sv, "-std"sv, "-MT"sv, "-MQ"sv};
constexpr std::array simple_flags{"-c"sv,
                                  "-g"sv,
                                  "-g0"sv,
                                  "-g1"sv,
                                  "-g2"sv,
                                  "-g3"sv,
                                  "-pipe"sv,
                                  "-pthread"sv,
                                  "-MMD"sv,
                                  "-MD"sv,
                                  "-MP"sv,
                                  "-nostdinc"sv,
                                  "-nostdinc++"sv,
                                  "-pedantic"sv,
                                  "-pedantic-errors"sv,
                                  "-ansi"sv,
                                  "-O0"sv,
                                  "-O1"sv,
                                  "-O2"sv,
                                  "-O3"sv,
                                  "-Os"sv,
                                  "-Oz"sv,
                                  "-Og"sv,
                                  "-fexceptions"sv,
                                  "-fno-exceptions"sv,
                                  "-frtti"sv,
                                  "-fno-rtti"sv,
                                  "-fPIC"sv,
                                  "-fpic"sv,
                                  "-fPIE"sv,
                                  "-fpie"sv,
                                  "-fvisibility=hidden"sv,
                                  "-fvisibility-inlines-hidden"sv,
                                  "-ffp-contract=off"sv,
                                  "-fno-fast-math"sv,
                                  "-fno-lto"sv,
                                  "-fstrict-aliasing"sv,
                                  "-frounding-math"sv};
constexpr std::array compiler_names{"clang"sv, "clang++"sv, "cc"sv,
                                    "c++"sv,   "gcc"sv,     "g++"sv};

template <std::size_t N>
auto has(std::array<std::string_view, N> const &values, std::string_view value)
    -> bool {
  return std::ranges::find(values, value) != values.end();
}

auto inside(fs::path const &path, fs::path const &root) -> bool {
  auto const relative = path.lexically_relative(root);

  return !relative.empty() && !relative.is_absolute() &&
         *relative.begin() != "..";
}

auto normalized_path(fs::path path) -> fs::path {
  path = path.lexically_normal();
  if (path != path.root_path() && path.filename().empty())
    path = path.parent_path();

  return path;
}

auto virtual_path(fs::path const &path, fs::path const &root) -> std::string {
  if (path == root)
    return "/src";

  return (fs::path{"/src"} / path.lexically_relative(root))
      .lexically_normal()
      .string();
}

auto approved_simple(std::string_view arg) -> bool {
  if (has(simple_flags, arg))
    return true;
  if ((!arg.starts_with("-W") && !arg.starts_with("-m")) ||
      arg.starts_with("-Wl,") || arg.starts_with("-Wa,") ||
      arg.starts_with("-Wp,"))
    return false;

  return std::ranges::all_of(arg, [](unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '=' || c == '+' || c == ',' ||
           c == '-' || c == '_' || c == '.';
  });
}

auto split_option(std::string_view arg)
    -> std::pair<std::string_view, std::optional<std::string_view>> {
  auto const equals = arg.find('=');
  if (equals != std::string_view::npos) {
    auto const option = arg.substr(0, equals);
    if (has(path_flags, option) || has(value_flags, option))
      return {option, arg.substr(equals + 1)};
  }

  for (auto prefix :
       {"-isystem"sv, "-iquote"sv, "-idirafter"sv, "-I"sv, "-D"sv, "-U"sv})
    if (arg.starts_with(prefix) && arg != prefix)
      return {prefix, arg.substr(prefix.size())};

  return {arg, std::nullopt};
}
} // namespace

auto normalize_compile_entry(compile_entry const &entry,
                             source_snapshot &snapshot,
                             runtime_manifest const &manifest)
    -> std::expected<normalized_entry, std::string> {
  auto const &root = snapshot.root();

  if (!entry.directory.is_absolute() ||
      entry.directory.native().find('\0') != std::string::npos)
    return std::unexpected{"invalid compilation directory"};

  auto const directory = normalized_path(entry.directory);
  if (!inside(directory, root))
    return std::unexpected{"foreign compilation directory"};

  std::error_code canonical_error;
  if (fs::canonical(entry.directory, canonical_error) != directory ||
      canonical_error)
    return std::unexpected{"symlinked compilation directory"};

  auto made = snapshot.directory(directory.lexically_relative(root));
  if (!made)
    return std::unexpected{made.error()};

  if (entry.file.empty() || entry.file.native().find('\0') != std::string::npos)
    return std::unexpected{"invalid compilation source"};

  auto const raw_source = directory / entry.file;

  auto const source = normalized_path(raw_source);
  if (!inside(source, root))
    return std::unexpected{"foreign compilation source"};
  if (snapshot.is_index(source.lexically_relative(root))) {
    if (raw_source != source)
      return std::unexpected{"invalid staged compilation source path"};
  } else if (fs::canonical(raw_source, canonical_error) != source ||
             canonical_error)
    return std::unexpected{"symlinked compilation source"};

  auto copied = snapshot.copy(source.lexically_relative(root));
  if (!copied)
    return std::unexpected{copied.error()};

  if (entry.arguments.empty() ||
      std::ranges::any_of(entry.arguments, [](auto const &arg) {
        return arg.empty() || arg.find('\0') != std::string::npos;
      }))
    return std::unexpected{"invalid compilation arguments"};

  fs::path const compiler{entry.arguments.front()};

  auto const compiler_name = compiler.filename().string();
  if (!has(compiler_names, compiler_name))
    return std::unexpected{"unapproved compiler: " + compiler.string()};

  if (compiler.has_parent_path()) {
    std::error_code error;

    auto const resolved = fs::canonical(compiler, error);
    if (error || std::ranges::find(manifest.compilers, resolved) ==
                     manifest.compilers.end())
      return std::unexpected{"unapproved compiler: " + compiler.string()};
  }

  normalized_entry result{virtual_path(source, root),
                          virtual_path(directory, root),
                          {compiler_name},
                          std::nullopt};

  bool found_source = false;

  for (std::size_t i = 1; i < entry.arguments.size(); ++i) {
    auto const &arg = entry.arguments[i];

    auto [option, supplied] = split_option(arg);
    if (has(path_flags, option) || has(value_flags, option)) {
      if (!supplied && ++i < entry.arguments.size())
        supplied = entry.arguments[i];
      if (!supplied || supplied->empty())
        return std::unexpected{"missing compilation argument: " +
                               std::string{option}};

      std::string value{*supplied};
      if (has(path_flags, option)) {
        auto const raw_path = directory / fs::path{value};
        auto const path = normalized_path(raw_path);

        bool const output =
            option == "-o" || option == "-MF" || option == "-MJ";

        std::error_code error;

        bool const staged_file =
            !output && !has(directory_flags, option) && inside(path, root) &&
            snapshot.is_index(path.lexically_relative(root));
        if (staged_file && raw_path != path)
          return std::unexpected{"invalid staged compilation path: " +
                                 path.string()};

        auto const resolved =
            staged_file ? path
                        : (output ? fs::weakly_canonical(raw_path, error)
                                  : fs::canonical(raw_path, error));
        if (error)
          return std::unexpected{"cannot resolve compilation path: " +
                                 path.string()};

        if (inside(resolved, root)) {
          if (path != resolved)
            return std::unexpected{"symlinked compilation path: " +
                                   path.string()};
          if (!output) {
            auto captured =
                has(directory_flags, option)
                    ? snapshot.tree(resolved.lexically_relative(root))
                    : snapshot.copy(resolved.lexically_relative(root));
            if (!captured)
              return std::unexpected{captured.error()};
          }

          value = virtual_path(resolved, root);
          if (option == "-o")
            result.output = value;
        } else if (!output && std::ranges::any_of(manifest.external_roots,
                                                  [&](auto const &base) {
                                                    return inside(resolved,
                                                                  base);
                                                  })) {
          value = resolved.string();
        } else
          return std::unexpected{"foreign compilation path: " + path.string()};
      }
      if (option == "-std" || option == "--target" || option == "--sysroot")
        result.arguments.push_back(std::string{option} + "=" + value);
      else {
        result.arguments.emplace_back(option);
        result.arguments.push_back(std::move(value));
      }
    } else if (approved_simple(arg))
      result.arguments.push_back(arg);
    else if (!arg.starts_with('-') && !found_source &&
             ((snapshot.is_index(source.lexically_relative(root)) &&
               normalized_path(directory / arg) == source) ||
              (fs::weakly_canonical(directory / arg, canonical_error) ==
                   source &&
               !canonical_error))) {
      result.arguments.push_back(result.file);

      found_source = true;
    } else
      return std::unexpected{"unsupported compilation argument: " + arg};
  }

  if (!found_source)
    return std::unexpected{"compilation command has no source operand"};

  return result;
}

} // namespace flow::format
