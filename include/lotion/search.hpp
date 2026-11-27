#pragma once

#include "lotion/document.hpp"
#include "lotion/piece_table.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lotion {

struct SearchOptions {
    bool case_sensitive = false;
    bool whole_word = false;
    bool use_regex = false;
};

struct SearchMatch {
    size_t start_offset = 0;
    size_t end_offset = 0;
    size_t line = 0;     // 0-based start line
    size_t col = 0;      // 0-based start byte col
    size_t end_line = 0; // 0-based end line
    size_t end_col = 0;  // 0-based end byte col

    size_t length() const noexcept { return end_offset - start_offset; }
    bool operator==(const SearchMatch& other) const = default;
};

struct FuzzyMatchResult {
    bool matched = false;
    int score = 0;
    std::vector<size_t> matched_indices; // byte/char indices into candidate
};

class SearchEngine {
public:
    // Finds all matches in buffer (plain text, case-sensitive, whole-word, or std::regex).
    static std::vector<SearchMatch> find_all(const PieceTable& buffer,
                                             std::string_view query,
                                             const SearchOptions& options = {},
                                             std::string* regex_error = nullptr,
                                             size_t max_matches = 100000);

    // Finds next match at or after `from_offset` (wraps to start if `wrap` is true).
    static std::optional<SearchMatch> find_next(const PieceTable& buffer,
                                                std::string_view query,
                                                size_t from_offset,
                                                const SearchOptions& options = {},
                                                bool wrap = true,
                                                std::string* regex_error = nullptr);

    // Finds previous match strictly before `from_offset` (wraps to end if `wrap` is true).
    static std::optional<SearchMatch> find_prev(const PieceTable& buffer,
                                                std::string_view query,
                                                size_t from_offset,
                                                const SearchOptions& options = {},
                                                bool wrap = true,
                                                std::string* regex_error = nullptr);

    // Replaces a single match in `doc` (records undo group & updates cursors).
    static bool replace_one(Document& doc,
                            const SearchMatch& match,
                            std::string_view replacement,
                            const SearchOptions& options = {},
                            std::string_view query = {});

    // Replaces all occurrences in `doc` in a single atomic undo group. Returns replacement count.
    static size_t replace_all(Document& doc,
                              std::string_view query,
                              std::string_view replacement,
                              const SearchOptions& options = {},
                              std::string* regex_error = nullptr);

    // Sublime-style fuzzy matcher returning score and matched character indices.
    static FuzzyMatchResult fuzzy_match(std::string_view query, std::string_view candidate);
};

} // namespace lotion
