#include "lotion/search.hpp"

#include <algorithm>
#include <cctype>
#include <limits>
#include <regex>

namespace lotion {

namespace {

inline char to_lower_ascii(char c) noexcept {
    if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
    return c;
}

inline bool is_word_char(char c) noexcept {
    const unsigned char uc = static_cast<unsigned char>(c);
    return std::isalnum(uc) != 0 || uc == '_' || uc >= 0x80u;
}

inline bool is_whole_word_boundary(std::string_view text, size_t start, size_t end) noexcept {
    const bool left_ok = (start == 0) || !is_word_char(text[start - 1]);
    const bool right_ok = (end >= text.size()) || !is_word_char(text[end]);
    return left_ok && right_ok;
}

struct LineTracker {
    size_t pos = 0;
    size_t line = 0;
    size_t line_start = 0;

    void advance_to(std::string_view text, size_t target) noexcept {
        while (pos < target && pos < text.size()) {
            if (text[pos] == '\n') {
                ++line;
                line_start = pos + 1;
            }
            ++pos;
        }
    }

    TextPosition position_at(std::string_view text, size_t target) noexcept {
        advance_to(text, target);
        return TextPosition{line, target - line_start};
    }
};

inline bool is_separator(char c) noexcept {
    return c == '/' || c == '\\' || c == '_' || c == '-' || c == '.' || c == ' ' || c == ':';
}

inline bool is_path_sep(char c) noexcept {
    return c == '/' || c == '\\';
}

inline bool is_upper_ascii(char c) noexcept {
    return c >= 'A' && c <= 'Z';
}

inline bool is_lower_ascii(char c) noexcept {
    return c >= 'a' && c <= 'z';
}

int char_position_bonus(std::string_view candidate, size_t idx) noexcept {
    if (idx == 0) return 14;
    const char prev = candidate[idx - 1];
    const char curr = candidate[idx];
    if (is_path_sep(prev)) return 18;
    if (is_separator(prev)) return 12;
    if (is_lower_ascii(prev) && is_upper_ascii(curr)) return 10;
    return 0;
}

} // namespace

std::vector<SearchMatch> SearchEngine::find_all(const PieceTable& buffer,
                                                std::string_view query,
                                                const SearchOptions& options,
                                                std::string* regex_error,
                                                size_t max_matches) {
    std::vector<SearchMatch> results;
    if (regex_error) regex_error->clear();
    if (query.empty() || buffer.empty() || max_matches == 0) {
        return results;
    }

    const std::string haystack = buffer.text();
    const std::string_view hay_view(haystack);

    if (options.use_regex) {
        try {
            auto flags = std::regex::ECMAScript;
            if (!options.case_sensitive) {
                flags |= std::regex::icase;
            }
            std::regex re(query.begin(), query.end(), flags);

            LineTracker start_tracker;
            LineTracker end_tracker;
            size_t search_pos = 0;

            while (search_pos <= haystack.size() && results.size() < max_matches) {
                std::smatch m;
                auto begin_it = haystack.cbegin() + static_cast<std::ptrdiff_t>(search_pos);
                auto match_flags = (search_pos > 0)
                                       ? std::regex_constants::match_prev_avail
                                       : std::regex_constants::match_default;
                if (!std::regex_search(begin_it, haystack.cend(), m, re, match_flags)) {
                    break;
                }

                const size_t match_start = search_pos + static_cast<size_t>(m.position(0));
                const size_t match_len = static_cast<size_t>(m.length(0));
                const size_t match_end = match_start + match_len;

                if (!options.whole_word || is_whole_word_boundary(hay_view, match_start, match_end)) {
                    const TextPosition sp = start_tracker.position_at(hay_view, match_start);
                    const TextPosition ep = end_tracker.position_at(hay_view, match_end);
                    results.push_back(SearchMatch{
                        match_start,
                        match_end,
                        sp.line,
                        sp.col,
                        ep.line,
                        ep.col,
                    });
                }

                if (match_len == 0) {
                    if (match_end >= haystack.size()) break;
                    search_pos = utf8_next_char(hay_view, match_end);
                } else {
                    search_pos = match_end;
                }
            }
        } catch (const std::regex_error& err) {
            if (regex_error) {
                *regex_error = err.what();
            }
        }
        return results;
    }

    // Plain-text search
    LineTracker start_tracker;
    LineTracker end_tracker;
    const size_t qlen = query.size();

    if (options.case_sensitive) {
        size_t pos = 0;
        while (pos + qlen <= hay_view.size() && results.size() < max_matches) {
            const size_t found = hay_view.find(query, pos);
            if (found == std::string_view::npos) break;
            const size_t found_end = found + qlen;
            if (!options.whole_word || is_whole_word_boundary(hay_view, found, found_end)) {
                const TextPosition sp = start_tracker.position_at(hay_view, found);
                const TextPosition ep = end_tracker.position_at(hay_view, found_end);
                results.push_back(SearchMatch{found, found_end, sp.line, sp.col, ep.line, ep.col});
                pos = found_end;
            } else {
                pos = found + 1;
            }
        }
    } else {
        std::string lower_query(qlen, '\0');
        for (size_t i = 0; i < qlen; ++i) {
            lower_query[i] = to_lower_ascii(query[i]);
        }
        const char first_lo = lower_query[0];
        const char first_hi = (first_lo >= 'a' && first_lo <= 'z')
                                  ? static_cast<char>(first_lo - 'a' + 'A')
                                  : first_lo;

        size_t pos = 0;
        const size_t limit = hay_view.size() >= qlen ? (hay_view.size() - qlen) : 0;
        if (hay_view.size() < qlen) return results;

        while (pos <= limit && results.size() < max_matches) {
            const char c = hay_view[pos];
            if (c == first_lo || c == first_hi) {
                bool match = true;
                for (size_t j = 1; j < qlen; ++j) {
                    if (to_lower_ascii(hay_view[pos + j]) != lower_query[j]) {
                        match = false;
                        break;
                    }
                }
                if (match) {
                    const size_t found_end = pos + qlen;
                    if (!options.whole_word || is_whole_word_boundary(hay_view, pos, found_end)) {
                        const TextPosition sp = start_tracker.position_at(hay_view, pos);
                        const TextPosition ep = end_tracker.position_at(hay_view, found_end);
                        results.push_back(
                            SearchMatch{pos, found_end, sp.line, sp.col, ep.line, ep.col});
                        pos = found_end;
                        continue;
                    }
                }
            }
            ++pos;
        }
    }

    return results;
}

std::optional<SearchMatch> SearchEngine::find_next(const PieceTable& buffer,
                                                   std::string_view query,
                                                   size_t from_offset,
                                                   const SearchOptions& options,
                                                   bool wrap,
                                                   std::string* regex_error) {
    auto matches = find_all(buffer, query, options, regex_error);
    if (matches.empty()) return std::nullopt;

    for (const auto& m : matches) {
        if (m.start_offset >= from_offset) {
            return m;
        }
    }
    if (wrap) {
        return matches.front();
    }
    return std::nullopt;
}

std::optional<SearchMatch> SearchEngine::find_prev(const PieceTable& buffer,
                                                   std::string_view query,
                                                   size_t from_offset,
                                                   const SearchOptions& options,
                                                   bool wrap,
                                                   std::string* regex_error) {
    auto matches = find_all(buffer, query, options, regex_error);
    if (matches.empty()) return std::nullopt;

    for (auto it = matches.rbegin(); it != matches.rend(); ++it) {
        if (it->start_offset < from_offset) {
            return *it;
        }
    }
    if (wrap) {
        return matches.back();
    }
    return std::nullopt;
}

bool SearchEngine::replace_one(Document& doc,
                               const SearchMatch& match,
                               std::string_view replacement,
                               const SearchOptions& options,
                               std::string_view query) {
    if (match.end_offset > doc.size() || match.start_offset > match.end_offset) {
        return false;
    }

    std::string final_replacement(replacement);
    if (options.use_regex && !query.empty()) {
        try {
            auto flags = std::regex::ECMAScript;
            if (!options.case_sensitive) flags |= std::regex::icase;
            std::regex re(query.begin(), query.end(), flags);
            const std::string matched_str = doc.buffer().substr(match.start_offset, match.length());
            final_replacement = std::regex_replace(matched_str, re, std::string(replacement));
        } catch (const std::regex_error&) {
            return false;
        }
    }

    const size_t old_lines = doc.line_count();
    const auto before = doc.snapshot_cursors();
    doc.buffer().begin_undo_group(before, false, 0);
    doc.buffer().replace(match.start_offset, match.length(), final_replacement);
    const size_t new_end = match.start_offset + final_replacement.size();
    doc.set_cursor(new_end, false);
    doc.buffer().end_undo_group(doc.snapshot_cursors());
    doc.notify_buffer_edited(match.line, old_lines, doc.line_count());
    return true;
}

size_t SearchEngine::replace_all(Document& doc,
                                 std::string_view query,
                                 std::string_view replacement,
                                 const SearchOptions& options,
                                 std::string* regex_error) {
    auto matches = find_all(doc.buffer(), query, options, regex_error);
    if (matches.empty()) return 0;

    std::optional<std::regex> re;
    if (options.use_regex) {
        try {
            auto flags = std::regex::ECMAScript;
            if (!options.case_sensitive) flags |= std::regex::icase;
            re.emplace(query.begin(), query.end(), flags);
        } catch (const std::regex_error& err) {
            if (regex_error) *regex_error = err.what();
            return 0;
        }
    }

    const size_t old_lines = doc.line_count();
    const size_t first_line = matches.front().line;
    const auto before = doc.snapshot_cursors();

    doc.buffer().begin_undo_group(before, false, 0);

    // Apply from last match to first so earlier offsets stay valid
    for (auto it = matches.rbegin(); it != matches.rend(); ++it) {
        std::string rep_str(replacement);
        if (re.has_value()) {
            const std::string matched_str = doc.buffer().substr(it->start_offset, it->length());
            rep_str = std::regex_replace(matched_str, *re, std::string(replacement));
        }
        doc.buffer().replace(it->start_offset, it->length(), rep_str);
    }

    // Clamp primary cursor cleanly
    const size_t clamped = std::min(doc.primary_cursor().head, doc.size());
    doc.set_cursor(clamped, false);
    doc.buffer().end_undo_group(doc.snapshot_cursors());
    doc.notify_buffer_edited(first_line, old_lines, doc.line_count());

    return matches.size();
}

FuzzyMatchResult SearchEngine::fuzzy_match(std::string_view query, std::string_view candidate) {
    FuzzyMatchResult res;
    if (query.empty()) {
        res.matched = true;
        res.score = 0;
        return res;
    }
    if (query.size() > candidate.size()) {
        return res;
    }

    // Fast O(N) subsequence rejection filter
    {
        size_t qi = 0;
        for (size_t ci = 0; ci < candidate.size() && qi < query.size(); ++ci) {
            if (to_lower_ascii(candidate[ci]) == to_lower_ascii(query[qi])) {
                ++qi;
            }
        }
        if (qi < query.size()) {
            return res;
        }
    }

    const size_t m = query.size();
    const size_t n = candidate.size();

    // Exact DP for typical palette/file names (sub-microsecond, optimal Sublime-style ranking)
    if (m <= 64 && n <= 512) {
        constexpr int kNegInf = -1000000000;
        // match_score[i * n + j]: best score matching query[0..i] ending at candidate[j]
        std::vector<int> match_score(m * n, kNegInf);
        std::vector<int> match_streak(m * n, 0);
        std::vector<int> prev_col(m * n, -1);

        // Find last path separator to reward basename matches
        size_t last_sep = std::string_view::npos;
        for (size_t j = 0; j < n; ++j) {
            if (is_path_sep(candidate[j])) last_sep = j;
        }

        for (size_t i = 0; i < m; ++i) {
            const char q_raw = query[i];
            const char q_low = to_lower_ascii(q_raw);

            int running_best = kNegInf;
            int running_best_col = -1;

            for (size_t j = 0; j < n; ++j) {
                const char c_raw = candidate[j];
                const char c_low = to_lower_ascii(c_raw);

                if (c_low == q_low) {
                    int base = char_position_bonus(candidate, j);
                    if (c_raw == q_raw) base += 2;
                    if (last_sep != std::string_view::npos && j > last_sep) {
                        base += 4; // Prefer matching inside filename over directory prefix
                    }

                    if (i == 0) {
                        // Slight penalty for leading unmatched chars
                        const int leading_pen = std::min<int>(static_cast<int>(j), 12);
                        match_score[j] = base - leading_pen;
                        match_streak[j] = 1;
                        prev_col[j] = -1;
                    } else if (j > 0) {
                        // Option A: extend consecutive streak from (i-1, j-1)
                        int best_val = kNegInf;
                        int best_prev = -1;
                        int best_st = 1;

                        const int consec_prev = match_score[(i - 1) * n + (j - 1)];
                        if (consec_prev > kNegInf / 2) {
                            const int st = match_streak[(i - 1) * n + (j - 1)] + 1;
                            const int consec_bonus = 14 + std::min(st, 6) * 3;
                            best_val = consec_prev + base + consec_bonus;
                            best_prev = static_cast<int>(j - 1);
                            best_st = st;
                        }

                        // Option B: jump from best previous match at col < j using O(1) tracked running_best
                        // (running_best stores max_{k < j} (match_score[i-1][k] + k))
                        if (running_best > kNegInf / 2) {
                            // gap = (j - 1 - k), penalty = -gap = k - (j - 1)
                            const int jump_val = running_best - static_cast<int>(j - 1) + base;
                            if (jump_val > best_val) {
                                best_val = jump_val;
                                best_prev = running_best_col;
                                best_st = 1;
                            }
                        }

                        match_score[i * n + j] = best_val;
                        match_streak[i * n + j] = best_st;
                        prev_col[i * n + j] = best_prev;
                    }
                }

                // Update running_best for next column's gap-penalized jump (uses row i-1 at column j)
                if (i > 0) {
                    const int ms_prev = match_score[(i - 1) * n + j];
                    if (ms_prev > kNegInf / 2) {
                        const int adjusted = ms_prev + static_cast<int>(j);
                        if (adjusted > running_best) {
                            running_best = adjusted;
                            running_best_col = static_cast<int>(j);
                        }
                    }
                }
            }
        }

        // Find best ending column on row m - 1
        int best_final = kNegInf;
        int end_col = -1;
        for (size_t j = 0; j < n; ++j) {
            if (match_score[(m - 1) * n + j] > best_final) {
                best_final = match_score[(m - 1) * n + j];
                end_col = static_cast<int>(j);
            }
        }

        if (end_col < 0) return res;

        res.matched = true;
        // Tie-breaker: slightly prefer shorter candidates & exact match bonus
        res.score = best_final - static_cast<int>(n - m) / 2;
        if (m == n) res.score += 30;

        res.matched_indices.resize(m);
        int col = end_col;
        for (size_t i = m; i-- > 0;) {
            res.matched_indices[i] = static_cast<size_t>(col);
            col = prev_col[i * n + static_cast<size_t>(col)];
        }
        return res;
    }

    // Fallback greedy match for very long strings
    res.matched = true;
    res.matched_indices.reserve(m);
    size_t qi = 0;
    int score = 0;
    size_t last_idx = std::string_view::npos;
    for (size_t ci = 0; ci < n && qi < m; ++ci) {
        if (to_lower_ascii(candidate[ci]) == to_lower_ascii(query[qi])) {
            score += char_position_bonus(candidate, ci);
            if (candidate[ci] == query[qi]) score += 2;
            if (last_idx != std::string_view::npos) {
                if (ci == last_idx + 1) {
                    score += 15;
                } else {
                    score -= static_cast<int>(ci - last_idx - 1);
                }
            }
            res.matched_indices.push_back(ci);
            last_idx = ci;
            ++qi;
        }
    }
    res.score = score - static_cast<int>(n - m) / 2;
    return res;
}

} // namespace lotion
