#include "index.hpp"
#include "staged.hpp"

#include <boost/ut.hpp>

#include <array>
#include <cstddef>
#include <exception>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

using namespace boost::ut;

int main(int argc, char **argv) try {
  auto const oid = std::string(40, 'a');

  "empty index"_test = [] { expect(flow::format::parse_index("")->empty()); };

  "parse changed paths without interpreting bytes"_test = [] {
    std::string bytes{"a\nname.hpp"};
    bytes.push_back('\0');
    bytes += "space and\ttab.cpp";
    bytes.push_back('\0');
    auto const paths = flow::format::parse_paths(bytes);

    expect(paths.has_value());
    if (paths) {
      expect(eq(paths->size(), std::size_t{2}));
      expect(eq(paths->at(0), std::string{"a\nname.hpp"}));
      expect(eq(paths->at(1), std::string{"space and\ttab.cpp"}));
    }
    expect(!flow::format::parse_paths("unterminated"));
    expect(!flow::format::parse_paths(std::string(1, '\0')));
    expect(!flow::format::parse_paths(bytes + bytes));
    expect(flow::format::parse_paths("")->empty());
  };

  "binary-safe paths and executable bit"_test = [&] {
    auto records = "100644 " + oid + " 0\tpath with\nnewline.hpp";
    records.push_back('\0');
    records += "100755 " + std::string(64, 'b') + " 0\texecutable";
    records.push_back('\0');
    auto const result = flow::format::parse_index(records);

    expect(result.has_value());
    if (result) {
      expect(eq(result->size(), std::size_t{2}));
      expect(eq(result->at(0).path, std::string{"path with\nnewline.hpp"}));
      expect(!result->at(0).executable);
      expect(result->at(1).executable);
    }
  };

  "reject truncated record"_test = [&] {
    expect(!flow::format::parse_index("100644 " + oid + " 0\tx"));
  };

  "reject unmerged and symlink entries"_test = [&] {
    for (auto entry : {"100644 1", "120000 0"}) {
      auto const specification = std::string_view{entry};
      auto record = std::string{specification.substr(0, 6)} + " " + oid + " " +
                    std::string{specification.substr(7)} + "\tx";
      record.push_back('\0');
      expect(!flow::format::parse_index(record));
    }
  };

  "reject invalid object and duplicate path"_test = [&] {
    auto record = "100644 " + oid + " 0\tx";
    record.push_back('\0');
    expect(!flow::format::parse_index(record + record));
    record[7] = 'z';
    expect(!flow::format::parse_index(record));
  };

  "select only requested entries"_test = [&] {
    auto records = "100644 " + oid + " 0\tchosen.hpp";
    records.push_back('\0');
    records += "120000 " + oid + " 0\tunrelated-link";
    records.push_back('\0');
    std::array selected{std::string{"chosen.hpp"}};
    auto const result = flow::format::select_index(records, selected);

    expect(result.has_value());
    if (result) {
      expect(eq(result->size(), std::size_t{1}));
      expect(eq(result->at(0).path, selected[0]));
    }

    std::array link{std::string{"unrelated-link"}};
    expect(!flow::format::select_index(records, link));
    std::array missing{std::string{"missing.hpp"}};
    expect(!flow::format::select_index(records, missing));
    std::array duplicate{selected[0], selected[0]};
    expect(!flow::format::select_index(records, duplicate));
    expect(!flow::format::select_index(records + records, selected));
  };

  "parse staged blobs as bytes"_test = [&] {
    std::array entries{flow::format::index_entry{"chosen.hpp", oid, false}};
    auto response = oid + " blob 3\na";
    response.push_back('\0');
    response += "b\n";
    auto const blobs = flow::format::parse_blobs(response, entries);

    expect(blobs.has_value());
    if (blobs) {
      expect(eq(blobs->size(), std::size_t{1}));
      expect(eq(blobs->at(0), std::string("a\0b", 3)));
    }
    expect(!flow::format::parse_blobs(response.substr(0, response.size() - 1),
                                      entries));
    expect(!flow::format::parse_blobs(response + "extra", entries));
    expect(!flow::format::parse_blobs(oid + " missing\n", entries));
    expect(!flow::format::parse_blobs(oid + " tree 0\n\n", entries));
    expect(!flow::format::parse_blobs(
        oid + " blob 9999999999999999999999999999\n", entries));
    expect(!flow::format::parse_blobs(std::string(40, 'b') + " blob 0\n\n",
                                      entries));
    std::array pair{entries[0], flow::format::index_entry{
                                    "empty.hpp", std::string(40, 'b'), false}};
    auto const pair_result = flow::format::parse_blobs(
        response + std::string(40, 'b') + " blob 0\n\n", pair);
    expect(pair_result.has_value());
    if (pair_result) {
      expect(eq(pair_result->size(), std::size_t{2}));
      expect(pair_result->at(1).empty());
    }
  };

  "reject a changing index"_test = [&] {
    std::string index = "100644 " + oid + " 0\tchosen.hpp";
    index.push_back('\0');
    std::string changed = "chosen.hpp";
    changed.push_back('\0');
    int reads = 0;
    flow::format::git_runner runner =
        [&](auto args, auto) -> std::expected<std::string, std::string> {
      if (args[0] == "diff" && args[1] != "--no-ext-diff")
        return std::unexpected{"external diff not disabled"};
      if (args[0] == "diff")
        return changed;
      if (args[0] == "ls-files")
        return ++reads == 1 ? index : index + index;
      return oid + " blob 0\n\n";
    };
    auto const result = flow::format::read_staged(runner);

    expect(!result);
    if (!result)
      expect(eq(result.error(),
                std::string{"index changed while reading staged files"}));
  };

  "reject a changing complete staged snapshot"_test = [&] {
    std::string index = "100644 " + oid + " 0\tchosen.hpp";
    index.push_back('\0');
    std::string names = "chosen.hpp";
    names.push_back('\0');
    int reads = 0;
    flow::format::git_runner runner =
        [&](auto args, auto) -> std::expected<std::string, std::string> {
      if (args[0] == "ls-files" && args.size() > 1 && args[1] == "--stage")
        return ++reads == 1 ? index : index + index;
      if (args[0] == "ls-files")
        return names;
      return oid + " blob 0\n\n";
    };
    auto result = flow::format::read_staged_snapshot(runner);

    expect(!result);
    if (!result)
      expect(eq(result.error(),
                std::string{"index changed while reading staged snapshot"}));
  };

  "propagate Git failure"_test = [] {
    flow::format::git_runner runner =
        [](auto, auto) -> std::expected<std::string, std::string> {
      return std::unexpected{"git failed"};
    };
    auto const result = flow::format::read_staged(runner);

    expect(!result);
    if (!result)
      expect(eq(result.error(), std::string{"git failed"}));
  };
  if (argc == 4) {
    "parse real Git index"_test = [&] {
      std::ifstream input(argv[1], std::ios::binary);
      expect(input.is_open());

      std::string const records{std::istreambuf_iterator<char>{input}, {}};
      std::array selected{std::string{"a\nname.hpp"}};
      auto const result = flow::format::select_index(records, selected);

      expect(result.has_value());
      if (result) {
        expect(eq(result->size(), std::size_t{1}));
        expect(eq(result->at(0).path, std::string{"a\nname.hpp"}));
      }
    };

    "parse real Git changed paths"_test = [&] {
      std::ifstream input(argv[2], std::ios::binary);
      expect(input.is_open());

      std::string const bytes{std::istreambuf_iterator<char>{input}, {}};
      auto const result = flow::format::parse_paths(bytes);

      expect(result.has_value());
      if (result) {
        expect(eq(result->size(), std::size_t{2}));
        expect(eq(result->at(0), std::string{"a\nname.hpp"}));
        expect(eq(result->at(1), std::string{"unrelated-link"}));
      }
    };

    "read real partially staged blob"_test = [&] {
      std::ifstream index_input(argv[1], std::ios::binary);
      std::string const records{std::istreambuf_iterator<char>{index_input},
                                {}};
      std::array selected{std::string{"a\nname.hpp"}};
      auto const entries = flow::format::select_index(records, selected);

      expect(entries.has_value());
      std::ifstream blob_input(argv[3], std::ios::binary);
      expect(blob_input.is_open());

      std::string const response{std::istreambuf_iterator<char>{blob_input},
                                 {}};
      if (entries) {
        auto const blobs = flow::format::parse_blobs(response, *entries);

        expect(blobs.has_value());
        if (blobs) {
          expect(eq(blobs->size(), std::size_t{1}));
          expect(eq(blobs->at(0), std::string{"staged content\n"}));
        }
      }
    };

    "orchestrate real Git snapshots"_test = [&] {
      auto load = [](char const *path) {
        std::ifstream input(path, std::ios::binary);

        return std::string{std::istreambuf_iterator<char>{input}, {}};
      };
      auto const index = load(argv[1]);
      auto const changed = load(argv[2]);
      auto const response = load(argv[3]);
      bool requested = false;
      flow::format::git_runner runner =
          [&](auto args,
              auto input) -> std::expected<std::string, std::string> {
        if (args[0] == "diff")
          return changed;
        if (args[0] == "ls-files")
          return index;
        auto entries = flow::format::select_index(
            index, std::array{std::string{"a\nname.hpp"}});
        if (!entries || input != entries->at(0).object + "\n")
          return std::unexpected{"wrong blob request"};
        requested = true;

        return response;
      };
      auto const files = flow::format::read_staged(runner);

      expect(requested);
      expect(files.has_value());
      if (files) {
        expect(eq(files->size(), std::size_t{1}));
        expect(eq(files->at(0).path, std::string{"a\nname.hpp"}));
        expect(eq(files->at(0).contents, std::string{"staged content\n"}));
      }
    };
  }
} catch (std::exception const &error) {
  std::cerr << "native index test: " << error.what() << '\n';

  return 1;
} catch (...) {
  std::cerr << "native index test: unknown exception\n";

  return 1;
}
