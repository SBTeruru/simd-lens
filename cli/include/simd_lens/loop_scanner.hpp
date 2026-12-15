// Finds the line range of a loop from its header line with a lightweight
// C++ token scan (docs/SPECIFICATION.md §5.4). Not a parser: it skips
// comments, literals and preprocessor lines and matches brackets.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace simd_lens {

class LoopScanner {
public:
    explicit LoopScanner(std::string_view source);

    // Last line (1-based) of the for / while / do loop whose keyword is the
    // first loop keyword on `line`, or nullopt when there is none or the
    // brackets do not match.
    std::optional<int> loop_end_line(int line) const;

    // Header line of the innermost for / while / do loop that starts above
    // `line` and whose range contains it, or nullopt. LLVM reports some loops
    // (e.g. "while (true) {") at the first statement of the body (§5.4).
    std::optional<int> enclosing_loop_line(int line) const;

private:
    struct Token {
        std::string text;
        int line;
    };

    // Index of the last token of the statement starting at `i`, or -1.
    long statement_end(long i, int depth) const;
    long match(long open) const;
    long find_loop_keyword(int line) const;
    bool is_loop_keyword(std::size_t k) const;

    std::vector<Token> tokens_;
    std::vector<bool> do_while_tail_;  // per token: the "while" closing a do loop
};

}  // namespace simd_lens
