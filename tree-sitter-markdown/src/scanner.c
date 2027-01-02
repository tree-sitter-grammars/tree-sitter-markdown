#include "tree_sitter/parser.h"
#include <stddef.h>
#include <string.h>

// For explanation of the tokens see grammar.js
typedef enum {
    LINE_ENDING,
    SOFT_LINE_ENDING,
    BLOCK_CLOSE,
    BLOCK_CONTINUATION,
    BLOCK_QUOTE_START,
    INDENTED_CHUNK_START,
    ATX_H1_MARKER,
    ATX_H2_MARKER,
    ATX_H3_MARKER,
    ATX_H4_MARKER,
    ATX_H5_MARKER,
    ATX_H6_MARKER,
    ATX_HEADING_CLOSE,
    SETEXT_H1_UNDERLINE,
    SETEXT_H2_UNDERLINE,
    THEMATIC_BREAK,
    LIST_MARKER_MINUS,
    LIST_MARKER_PLUS,
    LIST_MARKER_STAR,
    LIST_MARKER_PARENTHESIS,
    LIST_MARKER_DOT,
    FENCED_CODE_BLOCK_START_BACKTICK,
    FENCED_CODE_BLOCK_START_TILDE,
    BLANK_LINE_START,
    FENCED_CODE_BLOCK_END_BACKTICK,
    FENCED_CODE_BLOCK_END_TILDE,
    HTML_BLOCK_START,
    CLOSE_BLOCK,
    NO_TEXT_LINE,
    ERROR,
    TRIGGER_ERROR,
    TOKEN_EOF,
    MINUS_METADATA,
    PLUS_METADATA,
    PIPE_TABLE_START,
    PIPE_TABLE_LINE_ENDING,
    PIPE_TABLE_EMPTY_CELL,
    NO_PIPE_TABLE,
    PARAGRAPH_START,
    TEXT_LINE,

    NUM_TOKEN_TYPES,
} TokenType;

// A block on the block stack.
//
// `HTML_BLOCK_1` to `HTML_BLOCK_5` are HTML blocks with the end condition of
// that number in the spec. `HTML_BLOCK_6` ends at a blank line, and is also
// used for start condition 7.
//
// `LIST_ITEM + n` is a list item whose content is indented by n + 2 columns,
// with n <= 15 (3 columns before the marker, 9 digits, 3 columns after it).
enum {
    NO_BLOCK,
    BLOCK_QUOTE,
    INDENTED_CODE_BLOCK,
    FENCED_CODE_BLOCK,
    HTML_BLOCK_1,
    HTML_BLOCK_2,
    HTML_BLOCK_3,
    HTML_BLOCK_4,
    HTML_BLOCK_5,
    HTML_BLOCK_6,
    LIST_ITEM,
};
typedef uint8_t Block;

// Determines if a character is an ASCII digit.
static bool is_ascii_digit(int32_t chr) {
    return chr >= '0' && chr <= '9';
}

// Determines if a character is an ASCII letter.
static bool is_ascii_letter(int32_t chr) {
    return (chr >= 'a' && chr <= 'z') || (chr >= 'A' && chr <= 'Z');
}

// Determines if a character is an ASCII letter or digit.
static bool is_ascii_alphanumeric(int32_t chr) {
    return is_ascii_letter(chr) || is_ascii_digit(chr);
}

static const char *const HTML_TAG_NAMES_RULE_1[] = {
    "pre", "script", "style", "textarea", NULL};

static const char *const HTML_TAG_NAMES_RULE_6[] = {
    "address",  "article",    "aside",  "base",     "basefont", "blockquote",
    "body",     "caption",    "center", "col",      "colgroup", "dd",
    "details",  "dialog",     "dir",    "div",      "dl",       "dt",
    "fieldset", "figcaption", "figure", "footer",   "form",     "frame",
    "frameset", "h1",         "h2",     "h3",       "h4",       "h5",
    "h6",       "head",       "header", "hr",       "html",     "iframe",
    "legend",   "li",         "link",   "main",     "menu",     "menuitem",
    "nav",      "noframes",   "ol",     "optgroup", "option",   "p",
    "param",    "search",     "section", "summary", "table",    "tbody",
    "td",       "tfoot",      "th",     "thead",    "title",    "tr",
    "track",    "ul", NULL};

// The tokens that can interrupt a paragraph, see also `in_paragraph`
static const bool paragraph_interrupt_symbols[NUM_TOKEN_TYPES] = {
    [BLOCK_QUOTE_START] = true,
    [ATX_H1_MARKER] = true,
    [SETEXT_H1_UNDERLINE] = true,
    [SETEXT_H2_UNDERLINE] = true,
    [THEMATIC_BREAK] = true,
    [LIST_MARKER_MINUS] = true,
    [LIST_MARKER_PLUS] = true,
    [LIST_MARKER_STAR] = true,
    [LIST_MARKER_PARENTHESIS] = true,
    [LIST_MARKER_DOT] = true,
    [FENCED_CODE_BLOCK_START_BACKTICK] = true,
    [FENCED_CODE_BLOCK_START_TILDE] = true,
    [BLANK_LINE_START] = true,
    [HTML_BLOCK_START] = true,
    [PIPE_TABLE_START] = true,
};

// The tokens that push a block onto the stack
static const TokenType block_start_symbols[] = {
    BLOCK_QUOTE_START,
    INDENTED_CHUNK_START,
    LIST_MARKER_MINUS,
    LIST_MARKER_PLUS,
    LIST_MARKER_STAR,
    LIST_MARKER_PARENTHESIS,
    LIST_MARKER_DOT,
    FENCED_CODE_BLOCK_START_BACKTICK,
    FENCED_CODE_BLOCK_START_TILDE,
    HTML_BLOCK_START,
};

// Once this many blocks are open, block markers are parsed as text. The number
// of blocks has to fit in a byte, and the blocks in the serialization buffer.
#define MAX_OPEN_BLOCKS 254

// State bitflags used with `Scanner.state`

// Currently matching (at the beginning of a line)
static const uint8_t STATE_MATCHING = 0x1 << 0;
// Last line break was inside a paragraph
static const uint8_t STATE_WAS_SOFT_LINE_BREAK = 0x1 << 1;
// Block should be closed after next line break
static const uint8_t STATE_CLOSE_BLOCK = 0x1 << 2;
// The last line break ended a paragraph because this line is the header of a
// table. The line is still a continuation line of the paragraph, so it can have
// any indentation, and lack the markers of the open blocks.
static const uint8_t STATE_TABLE_HEADER = 0x1 << 3;

typedef struct {
    // The fields up to the open blocks are serialized as they are

    // Parser state flags
    uint8_t state;
    // Number of blocks that have been matched so far. Only changes during
    // matching and is reset after every line ending
    uint8_t matched;
    // The current column. Used to decide how many spaces a tab should equal
    uint8_t column;
    uint8_t open_block_count;
    // Consumed but "unused" indentation. Sometimes a tab needs to be "split" to
    // be used in multiple tokens.
    uint16_t indentation;
    // The delimiter length of the currently open fenced code block
    uint16_t fence_length;
    // A stack of open blocks
    Block open_blocks[MAX_OPEN_BLOCKS];

    // The fields from here on are only used during a scan.

    // Look for a block that interrupts a paragraph, without producing a token
    bool simulate;
    // Whether `mark_end` was called for the current token
    bool marked;
    // The unescaped pipes that were consumed for the current token
    bool escaped;
    bool ending_pipe;
    size_t pipe_count;
} Scanner;

static void open_block(Scanner *s, Block block) {
    if (!s->simulate) {
        s->open_blocks[s->open_block_count++] = block;
    }
}

static Block last_block(const Scanner *s) {
    return s->open_block_count > 0 ? s->open_blocks[s->open_block_count - 1]
                                   : NO_BLOCK;
}

static bool all_matched(const Scanner *s) {
    return s->matched == s->open_block_count;
}

// Whether this line continues a paragraph, so it does not have to match all of
// the open blocks
static bool is_continuation_line(const Scanner *s) {
    return s->state & (STATE_WAS_SOFT_LINE_BREAK | STATE_TABLE_HEADER);
}

// Whether a block that starts here would interrupt a paragraph, or follow a
// link reference definition, which is a part of a paragraph as well
static bool in_paragraph(const Scanner *s) {
    return s->simulate || is_continuation_line(s);
}

static void set_matching(Scanner *s, bool matching) {
    if (matching) {
        s->state |= STATE_MATCHING;
    } else {
        s->state &= ~STATE_MATCHING;
    }
}

static void mark_end(Scanner *s, TSLexer *lexer) {
    s->marked = true;
    if (!s->simulate) {
        lexer->mark_end(lexer);
    }
}

static bool emit(TSLexer *lexer, TokenType token) {
    lexer->result_symbol = token;
    return true;
}

// Advance the lexer one character
// Also keeps track of the current column, counting tabs as spaces with tab stop
// 4 See https://github.github.com/gfm/#tabs
static uint16_t advance(Scanner *s, TSLexer *lexer) {
    uint16_t size = 1;
    if (lexer->lookahead == '\t') {
        size = 4 - s->column;
        s->column = 0;
    } else {
        s->column = (s->column + 1) % 4;
    }
    if (lexer->lookahead == '|' && !s->escaped) {
        s->pipe_count++;
        s->ending_pipe = true;
    } else if (lexer->lookahead != ' ' && lexer->lookahead != '\t') {
        s->ending_pipe = false;
    }
    s->escaped = lexer->lookahead == '\\' && !s->escaped;
    lexer->advance(lexer, false);
    return size;
}

static bool at_space(const TSLexer *lexer) {
    return lexer->lookahead == ' ' || lexer->lookahead == '\t';
}

// Whether the lexer is at a line ending or at the end of the input, which may
// end the last line instead.
static bool at_line_end(TSLexer *lexer) {
    return lexer->lookahead == '\n' || lexer->lookahead == '\r' ||
           lexer->eof(lexer);
}

// Consume spaces and tabs, and return their width
static uint16_t skip_spaces(Scanner *s, TSLexer *lexer) {
    uint16_t width = 0;
    while (at_space(lexer)) {
        width += advance(s, lexer);
    }
    return width;
}

// Consume all of `chr`, and return how many there were
static size_t skip_run(Scanner *s, TSLexer *lexer, char chr) {
    size_t count = 0;
    while (lexer->lookahead == chr) {
        advance(s, lexer);
        count++;
    }
    return count;
}

static void skip_line(Scanner *s, TSLexer *lexer) {
    while (!at_line_end(lexer)) {
        advance(s, lexer);
    }
}

// Consume a line ending, and return whether there was one
static bool skip_newline(Scanner *s, TSLexer *lexer) {
    if (lexer->lookahead == '\r') {
        advance(s, lexer);
        if (lexer->lookahead == '\n') {
            advance(s, lexer);
        }
    } else if (lexer->lookahead == '\n') {
        advance(s, lexer);
    } else {
        return false;
    }
    s->indentation = 0;
    s->column = 0;
    return true;
}

// Try to match the given block, i.e. consume all tokens that belong to the
// block. These are
// 1. indentation for list items and indented code blocks
// 2. '>' for block quotes
// Returns true if the block is matched and false otherwise
static bool match(Scanner *s, TSLexer *lexer, Block block) {
    uint16_t width;
    switch (block) {
        case BLOCK_QUOTE:
            s->indentation += skip_spaces(s, lexer);
            if (lexer->lookahead != '>' || s->indentation > 3) {
                return false;
            }
            advance(s, lexer);
            s->indentation = at_space(lexer) ? advance(s, lexer) - 1 : 0;
            return true;
        case INDENTED_CODE_BLOCK:
            width = 4;
            break;
        default:
            if (block < LIST_ITEM) {
                // Fenced code and HTML blocks go on until their end is found
                return true;
            }
            width = block - LIST_ITEM + 2;
    }
    while (s->indentation < width && at_space(lexer)) {
        s->indentation += advance(s, lexer);
    }
    bool newline = lexer->lookahead == '\n' || lexer->lookahead == '\r';
    if (s->indentation >= width && !(block == INDENTED_CODE_BLOCK && newline)) {
        s->indentation -= width;
        return true;
    }
    // A blank line belongs to a list item
    if (block >= LIST_ITEM && newline) {
        s->indentation = 0;
        return true;
    }
    return false;
}

static bool parse_fenced_code_block(Scanner *s, TSLexer *lexer,
                                    const bool *valid_symbols, char delimiter,
                                    TokenType start, TokenType end) {
    // Return before counting the (possibly long) run, which would otherwise be
    // O(n^2) across a paragraph.
    if (s->indentation > 3 || (!valid_symbols[start] && !valid_symbols[end])) {
        return false;
    }
    size_t length = skip_run(s, lexer, delimiter);
    if (length < 3 && !valid_symbols[end]) {
        return false;
    }
    if (length > UINT16_MAX) {
        length = UINT16_MAX;
    }
    mark_end(s, lexer);
    if (valid_symbols[end] && length >= s->fence_length) {
        skip_spaces(s, lexer);
        if (lexer->eof(lexer)) {
            // Nothing follows to consume the trailing whitespace
            mark_end(s, lexer);
        }
        if (at_line_end(lexer)) {
            s->fence_length = 0;
            return emit(lexer, end);
        }
    }
    if (!valid_symbols[start]) {
        return false;
    }
    // The info string after backticks cannot contain any backticks
    while (delimiter == '`' && !at_line_end(lexer)) {
        if (lexer->lookahead == '`') {
            return false;
        }
        advance(s, lexer);
    }
    open_block(s, FENCED_CODE_BLOCK);
    s->fence_length = (uint16_t)length;
    s->indentation = 0;
    return emit(lexer, start);
}

// Whether a list item can start with this marker. Empty items and ordered lists
// that do not start with 1 cannot interrupt a paragraph.
static bool can_start_list_item(const Scanner *s, bool interrupts) {
    return interrupts || !in_paragraph(s) || !all_matched(s);
}

// Emit a list marker with `digits` digits that is followed by whitespace
static bool start_list_item(Scanner *s, TSLexer *lexer, TokenType marker,
                            size_t digits, uint16_t spaces, bool empty) {
    // The content starts after the whitespace, or one column after the marker
    // if it is empty or starts with an indented code block
    uint16_t extra = empty ? 0 : spaces - 1;
    uint16_t width = s->indentation + (uint16_t)digits;
    if (extra <= 3) {
        width += extra;
        extra = 0;
    }
    s->indentation = extra;
    open_block(s, (Block)(LIST_ITEM + width));
    return emit(lexer, marker);
}

// Consume the lines up to one that only contains the closing delimiter
static bool parse_metadata(Scanner *s, TSLexer *lexer, char delimiter,
                           TokenType token) {
    while (skip_newline(s, lexer)) {
        if (skip_run(s, lexer, delimiter) == 3) {
            skip_spaces(s, lexer);
            if (at_line_end(lexer)) {
                skip_newline(s, lexer);
                mark_end(s, lexer);
                return emit(lexer, token);
            }
        }
        skip_line(s, lexer);
    }
    return false;
}

// Thematic breaks, and everything else that starts with `*`, `-` or `_`
static bool parse_marker_run(Scanner *s, TSLexer *lexer,
                             const bool *valid_symbols, char marker) {
    TokenType list_marker =
        marker == '-' ? LIST_MARKER_MINUS : LIST_MARKER_STAR;
    bool list_item = marker != '_' && valid_symbols[list_marker];
    // A setext underline cannot be a lazy continuation line
    bool underline =
        marker == '-' && valid_symbols[SETEXT_H2_UNDERLINE] && all_matched(s);
    bool metadata = marker == '-' && valid_symbols[MINUS_METADATA];
    // Return before consuming the (possibly long) run, which would otherwise be
    // O(n^2) across a paragraph.
    if (s->indentation > 3 || !(list_item || underline || metadata ||
                                valid_symbols[THEMATIC_BREAK])) {
        return false;
    }

    size_t count = skip_run(s, lexer, marker);
    uint16_t spaces = skip_spaces(s, lexer);
    bool empty = at_line_end(lexer);
    uint8_t column = s->column;
    list_item = list_item && count == 1 && (spaces > 0 || empty) &&
                can_start_list_item(s, !empty);
    if (list_item) {
        mark_end(s, lexer);
    }
    bool contiguous = empty;
    while (lexer->lookahead == marker) {
        count += skip_run(s, lexer, marker);
        skip_spaces(s, lexer);
    }

    bool found = false;
    if (at_line_end(lexer)) {
        if (underline && contiguous) {
            found = emit(lexer, SETEXT_H2_UNDERLINE);
        } else if (count >= 3 && valid_symbols[THEMATIC_BREAK]) {
            found = emit(lexer, THEMATIC_BREAK);
        }
    }
    if (found) {
        mark_end(s, lexer);
        s->indentation = 0;
    } else if (list_item) {
        // The rest of the line is read again
        s->column = column;
        return start_list_item(s, lexer, list_marker, 0, spaces, empty);
    }
    if (metadata && contiguous && count == 3 &&
        parse_metadata(s, lexer, '-', MINUS_METADATA)) {
        return true;
    }
    return found;
}

static bool parse_block_quote(Scanner *s, TSLexer *lexer,
                              const bool *valid_symbols) {
    if (!valid_symbols[BLOCK_QUOTE_START] || !match(s, lexer, BLOCK_QUOTE)) {
        return false;
    }
    open_block(s, BLOCK_QUOTE);
    return emit(lexer, BLOCK_QUOTE_START);
}

static bool parse_atx_heading(Scanner *s, TSLexer *lexer,
                              const bool *valid_symbols) {
    if (!valid_symbols[ATX_H1_MARKER] || s->indentation > 3) {
        return false;
    }
    size_t level = skip_run(s, lexer, '#');
    if (level > 6 || !(at_space(lexer) || at_line_end(lexer))) {
        return false;
    }
    s->indentation = 0;
    // The markers for the six levels follow each other
    return emit(lexer, (TokenType)(ATX_H1_MARKER + level - 1));
}

// A closing sequence includes its separating whitespace and must be the last
// non-whitespace text on the line. Otherwise it is a part of the text.
static bool parse_atx_heading_close(Scanner *s, TSLexer *lexer,
                                    const bool *valid_symbols) {
    s->indentation = 0;
    skip_run(s, lexer, '#');
    mark_end(s, lexer);
    skip_spaces(s, lexer);
    if (at_line_end(lexer)) {
        mark_end(s, lexer);
        return emit(lexer, ATX_HEADING_CLOSE);
    }
    return !valid_symbols[NO_TEXT_LINE] && emit(lexer, TEXT_LINE);
}

static bool parse_setext_underline(Scanner *s, TSLexer *lexer,
                                   const bool *valid_symbols) {
    if (!valid_symbols[SETEXT_H1_UNDERLINE] || s->indentation > 3 ||
        !all_matched(s)) {
        return false;
    }
    skip_run(s, lexer, '=');
    skip_spaces(s, lexer);
    return at_line_end(lexer) && emit(lexer, SETEXT_H1_UNDERLINE);
}

static bool parse_plus(Scanner *s, TSLexer *lexer, const bool *valid_symbols) {
    if (s->indentation > 3 ||
        !(valid_symbols[LIST_MARKER_PLUS] || valid_symbols[PLUS_METADATA])) {
        return false;
    }
    size_t count = skip_run(s, lexer, '+');
    uint16_t spaces = skip_spaces(s, lexer);
    bool empty = at_line_end(lexer);
    if (count == 3 && valid_symbols[PLUS_METADATA]) {
        return parse_metadata(s, lexer, '+', PLUS_METADATA);
    }
    return count == 1 && (spaces > 0 || empty) &&
           valid_symbols[LIST_MARKER_PLUS] && can_start_list_item(s, !empty) &&
           start_list_item(s, lexer, LIST_MARKER_PLUS, 0, spaces, empty);
}

static bool parse_ordered_list_marker(Scanner *s, TSLexer *lexer,
                                      const bool *valid_symbols) {
    if (s->indentation > 3 || !(valid_symbols[LIST_MARKER_PARENTHESIS] ||
                                valid_symbols[LIST_MARKER_DOT])) {
        return false;
    }
    size_t digits = 0;
    uint32_t number = 0;
    while (is_ascii_digit(lexer->lookahead)) {
        if (++digits > 9) {
            return false;
        }
        number = number * 10 + (uint32_t)(lexer->lookahead - '0');
        advance(s, lexer);
    }
    if (lexer->lookahead != '.' && lexer->lookahead != ')') {
        return false;
    }
    TokenType marker =
        lexer->lookahead == '.' ? LIST_MARKER_DOT : LIST_MARKER_PARENTHESIS;
    advance(s, lexer);
    uint16_t spaces = skip_spaces(s, lexer);
    bool empty = at_line_end(lexer);
    return (spaces > 0 || empty) && valid_symbols[marker] &&
           can_start_list_item(s, number == 1 && !empty) &&
           start_list_item(s, lexer, marker, digits, spaces, empty);
}

static bool is_one_of(const char *name, const char *const *names) {
    for (; *names != NULL; names++) {
        if (strcmp(name, *names) == 0) {
            return true;
        }
    }
    return false;
}

// See https://spec.commonmark.org/0.31.2/#attribute-value-specification
static bool skip_attribute_value(Scanner *s, TSLexer *lexer) {
    if (lexer->lookahead == '\'' || lexer->lookahead == '"') {
        int32_t delimiter = lexer->lookahead;
        do {
            advance(s, lexer);
        } while (lexer->lookahead != delimiter && !at_line_end(lexer));
        if (lexer->lookahead != delimiter) {
            return false;
        }
        advance(s, lexer);
        return true;
    }
    bool found = false;
    while (!at_space(lexer) && !at_line_end(lexer) &&
           lexer->lookahead != '"' && lexer->lookahead != '\'' &&
           lexer->lookahead != '=' && lexer->lookahead != '<' &&
           lexer->lookahead != '>' && lexer->lookahead != '`') {
        advance(s, lexer);
        found = true;
    }
    return found;
}

// Consume the attributes of an open tag up to `/` or `>`, see
// https://spec.commonmark.org/0.31.2/#attribute
static bool skip_attributes(Scanner *s, TSLexer *lexer) {
    bool had_whitespace = skip_spaces(s, lexer) > 0;
    while (lexer->lookahead != '/' && lexer->lookahead != '>') {
        if (!had_whitespace ||
            !(is_ascii_letter(lexer->lookahead) || lexer->lookahead == '_' ||
              lexer->lookahead == ':')) {
            return false;
        }
        while (is_ascii_alphanumeric(lexer->lookahead) ||
               lexer->lookahead == '_' || lexer->lookahead == '.' ||
               lexer->lookahead == ':' || lexer->lookahead == '-') {
            advance(s, lexer);
        }
        had_whitespace = skip_spaces(s, lexer) > 0;
        if (lexer->lookahead == '=') {
            advance(s, lexer);
            skip_spaces(s, lexer);
            if (!skip_attribute_value(s, lexer)) {
                return false;
            }
            had_whitespace = skip_spaces(s, lexer) > 0;
        }
    }
    return true;
}

// Returns the HTML block that starts at this `<`, if there is one. See
// https://spec.commonmark.org/0.31.2/#html-blocks
static Block html_block(Scanner *s, TSLexer *lexer) {
    advance(s, lexer);
    if (lexer->lookahead == '?') {
        return HTML_BLOCK_3;
    }
    if (lexer->lookahead == '!') {
        advance(s, lexer);
        if (is_ascii_letter(lexer->lookahead)) {
            return HTML_BLOCK_4;
        }
        bool comment = lexer->lookahead == '-';
        for (const char *chr = comment ? "--" : "[CDATA["; *chr != 0; chr++) {
            if (lexer->lookahead != *chr) {
                return NO_BLOCK;
            }
            advance(s, lexer);
        }
        return comment ? HTML_BLOCK_2 : HTML_BLOCK_5;
    }

    bool closing = lexer->lookahead == '/';
    if (closing) {
        advance(s, lexer);
    }
    if (!is_ascii_letter(lexer->lookahead)) {
        return NO_BLOCK;
    }
    // The longest known name has 10 characters
    char name[12] = {0};
    size_t length = 0;
    while (is_ascii_alphanumeric(lexer->lookahead) || lexer->lookahead == '-') {
        if (length < sizeof(name) - 1) {
            name[length++] = (char)(lexer->lookahead | 0x20);
        }
        advance(s, lexer);
    }
    bool name_end =
        at_space(lexer) || lexer->lookahead == '>' || at_line_end(lexer);
    if (name_end && !closing && is_one_of(name, HTML_TAG_NAMES_RULE_1)) {
        return HTML_BLOCK_1;
    }
    bool known = is_one_of(name, HTML_TAG_NAMES_RULE_6);
    if (name_end && known) {
        return HTML_BLOCK_6;
    }

    // Any other complete tag that is alone on its line. It cannot interrupt a
    // paragraph.
    if (closing) {
        skip_spaces(s, lexer);
    } else if (!skip_attributes(s, lexer)) {
        return NO_BLOCK;
    }
    if (lexer->lookahead == '/' && (known || !closing)) {
        advance(s, lexer);
    }
    if (lexer->lookahead != '>') {
        return NO_BLOCK;
    }
    advance(s, lexer);
    if (known) {
        return HTML_BLOCK_6;
    }
    skip_spaces(s, lexer);
    return at_line_end(lexer) && !in_paragraph(s) ? HTML_BLOCK_6 : NO_BLOCK;
}

// The start token is zero width, since the first line can meet the end
// condition as well, e.g. `<!-->`.
static bool parse_html_block(Scanner *s, TSLexer *lexer,
                             const bool *valid_symbols) {
    if (!valid_symbols[HTML_BLOCK_START] || s->indentation > 3) {
        return false;
    }
    Block block = html_block(s, lexer);
    if (block == NO_BLOCK) {
        return false;
    }
    open_block(s, block);
    s->marked = true;
    s->indentation = 0;
    return emit(lexer, HTML_BLOCK_START);
}

static bool ends_with(const char *text, size_t length, const char *end) {
    size_t end_length = strlen(end);
    return length >= end_length &&
           memcmp(text + length - end_length, end, end_length) == 0;
}

// Whether the line up to and including a `>` contains the end of the block
static bool is_html_block_end(Block block, const char *text, size_t length) {
    switch (block) {
        case HTML_BLOCK_1:
            return ends_with(text, length, "</pre>") ||
                   ends_with(text, length, "</script>") ||
                   ends_with(text, length, "</style>") ||
                   ends_with(text, length, "</textarea>");
        case HTML_BLOCK_2:
            return ends_with(text, length, "-->");
        case HTML_BLOCK_3:
            return ends_with(text, length, "?>");
        case HTML_BLOCK_4:
            return true;
        case HTML_BLOCK_5:
            return ends_with(text, length, "]]>");
        default:
            return false;
    }
}

// Consume the rest of a line of text without the whitespace at the end. In a
// heading, the text ends before anything that may be the closing sequence.
static bool parse_text_line(Scanner *s, TSLexer *lexer,
                            const bool *valid_symbols) {
    Block block = last_block(s);
    bool html = block >= HTML_BLOCK_1 && block <= HTML_BLOCK_5;
    // The last characters in lower case. The longest end is `</textarea>`.
    char text[11];
    size_t length = 0;
    bool after_space = false;
    while (!at_line_end(lexer)) {
        if (after_space && lexer->lookahead == '#' &&
            valid_symbols[ATX_HEADING_CLOSE]) {
            skip_run(s, lexer, '#');
            if (at_space(lexer) || at_line_end(lexer)) {
                break;
            }
        }
        if (html) {
            if (length == sizeof(text)) {
                memmove(text, text + 1, --length);
            }
            int32_t chr = lexer->lookahead;
            if (is_ascii_letter(chr)) {
                chr |= 0x20;
            }
            text[length++] = (char)(chr < 0x80 ? chr : 0);
            if (chr == '>' && is_html_block_end(block, text, length)) {
                s->state |= STATE_CLOSE_BLOCK;
            }
        }
        after_space = at_space(lexer);
        advance(s, lexer);
        if (!after_space) {
            mark_end(s, lexer);
        }
    }
    s->indentation = 0;
    return emit(lexer, TEXT_LINE);
}

// Text that does not start any other block. A paragraph starts with a zero
// width token, since the scanner has to look at the next line first to exclude
// a table. It may also be a link reference definition if it starts with a `[`,
// or the title of one. Then the grammar parses both with smaller tokens, until
// the definition is ruled out.
static bool parse_text(Scanner *s, TSLexer *lexer, const bool *valid_symbols,
                       int32_t first) {
    if (valid_symbols[PARAGRAPH_START]) {
        if (first == '[' || (valid_symbols[NO_TEXT_LINE] &&
                             (first == '"' || first == '\'' || first == '('))) {
            return false;
        }
        s->indentation = 0;
        return emit(lexer, PARAGRAPH_START);
    }
    return valid_symbols[TEXT_LINE] && !valid_symbols[NO_TEXT_LINE] &&
           parse_text_line(s, lexer, valid_symbols);
}

// Whether the rest of the line is a single `|`, which GFM does not read as a
// table row.
static bool parse_lone_pipe(Scanner *s, TSLexer *lexer) {
    advance(s, lexer);
    skip_spaces(s, lexer);
    return at_line_end(lexer);
}

// Consume a delimiter row, and return its number of cells, or 0 if there is
// none
static size_t skip_delimiter_row(Scanner *s, TSLexer *lexer) {
    size_t cells = 0;
    // A row of only `-` is a setext underline
    bool only_minus = true;
    if (lexer->lookahead == '|') {
        only_minus = false;
        advance(s, lexer);
    }
    bool list_item = only_minus;
    do {
        skip_spaces(s, lexer);
        // The row may end with a pipe
        if (cells > 0 && at_line_end(lexer)) {
            break;
        }
        if (lexer->lookahead == ':') {
            only_minus = false;
            list_item = false;
            advance(s, lexer);
        }
        size_t length = skip_run(s, lexer, '-');
        list_item = list_item && length == 1 && at_space(lexer);
        // Every cell needs a `-`
        if (length == 0 || list_item) {
            return 0;
        }
        cells++;
        if (lexer->lookahead == ':') {
            only_minus = false;
            advance(s, lexer);
        }
        skip_spaces(s, lexer);
        if (lexer->lookahead != '|') {
            break;
        }
        only_minus = false;
        advance(s, lexer);
    } while (true);
    return only_minus || !at_line_end(lexer) ? 0 : cells;
}

// Look for a delimiter row in the next line that has as many cells as this
// line, whose start may have been consumed already, see `advance`
static bool parse_pipe_table(Scanner *s, TSLexer *lexer, bool starting_pipe) {
    bool empty = starting_pipe;
    while (!at_line_end(lexer)) {
        if (!at_space(lexer) && s->pipe_count > 0) {
            empty = false;
        }
        advance(s, lexer);
    }
    // a line with only one pipe
    if (empty) {
        return false;
    }
    size_t cell_count =
        s->pipe_count + 1 - (starting_pipe ? 1 : 0) - (s->ending_pipe ? 1 : 0);

    if (!skip_newline(s, lexer)) {
        return false;
    }
    for (uint8_t i = 0; i < s->open_block_count; i++) {
        if (!match(s, lexer, s->open_blocks[i])) {
            return false;
        }
    }
    s->indentation += skip_spaces(s, lexer);
    return s->indentation <= 3 && skip_delimiter_row(s, lexer) == cell_count &&
           emit(lexer, PIPE_TABLE_START);
}

// Look for the start or end of a block based on the first character after the
// whitespace of a line
static bool parse_block(Scanner *s, TSLexer *lexer, const bool *valid_symbols) {
    switch (lexer->lookahead) {
        case '`':
            return parse_fenced_code_block(s, lexer, valid_symbols, '`',
                                           FENCED_CODE_BLOCK_START_BACKTICK,
                                           FENCED_CODE_BLOCK_END_BACKTICK);
        case '~':
            return parse_fenced_code_block(s, lexer, valid_symbols, '~',
                                           FENCED_CODE_BLOCK_START_TILDE,
                                           FENCED_CODE_BLOCK_END_TILDE);
        case '*':
        case '-':
        case '_':
            return parse_marker_run(s, lexer, valid_symbols,
                                    (char)lexer->lookahead);
        case '+':
            return parse_plus(s, lexer, valid_symbols);
        case '>':
            return parse_block_quote(s, lexer, valid_symbols);
        case '#':
            return parse_atx_heading(s, lexer, valid_symbols);
        case '=':
            return parse_setext_underline(s, lexer, valid_symbols);
        case '<':
            return parse_html_block(s, lexer, valid_symbols);
        default:
            return is_ascii_digit(lexer->lookahead) &&
                   parse_ordered_list_marker(s, lexer, valid_symbols);
    }
}

static bool scan_line_ending(Scanner *s, TSLexer *lexer,
                             const bool *valid_symbols);

// Scan a token in a line whose open blocks have been matched
static bool scan_line(Scanner *s, TSLexer *lexer, const bool *valid_symbols) {
    bool has_whitespace = at_space(lexer);
    s->indentation += skip_spaces(s, lexer);
    bool line_end = at_line_end(lexer);

    if (valid_symbols[INDENTED_CHUNK_START] && !in_paragraph(s) &&
        s->indentation >= 4 && !line_end) {
        s->indentation -= 4;
        open_block(s, INDENTED_CODE_BLOCK);
        return emit(lexer, INDENTED_CHUNK_START);
    }
    if (line_end) {
        // Only whitespace was left. It becomes part of the token.
        if (valid_symbols[TOKEN_EOF] && lexer->eof(lexer)) {
            return emit(lexer, TOKEN_EOF);
        }
        if (valid_symbols[BLANK_LINE_START]) {
            return emit(lexer, BLANK_LINE_START);
        }
        if (lexer->eof(lexer)) {
            return valid_symbols[TEXT_LINE] && !valid_symbols[NO_TEXT_LINE] &&
                   emit(lexer, TEXT_LINE);
        }
        return scan_line_ending(s, lexer, valid_symbols);
    }
    if (lexer->lookahead == '#' && valid_symbols[ATX_HEADING_CLOSE] &&
        has_whitespace) {
        return parse_atx_heading_close(s, lexer, valid_symbols);
    }

    // Some tokens are zero width: tables, HTML blocks and paragraphs. They can
    // start with the same characters as other blocks, so mark this position,
    // and go on with the rest of the line if there is no other block.
    int32_t first = lexer->lookahead;
    mark_end(s, lexer);
    s->marked = false;
    s->escaped = false;
    s->ending_pipe = false;
    s->pipe_count = 0;
    if (parse_block(s, lexer, valid_symbols)) {
        if (!s->marked) {
            mark_end(s, lexer);
        }
        return true;
    }
    return (valid_symbols[PIPE_TABLE_START] && !s->marked &&
            parse_pipe_table(s, lexer, first == '|')) ||
           parse_text(s, lexer, valid_symbols, first);
}

// Match the open blocks at the start of a line, or close the ones that do not
// match. Returns false for a lazy continuation line.
static bool match_blocks(Scanner *s, TSLexer *lexer) {
    bool found = false;
    while (!all_matched(s)) {
        if (s->matched == s->open_block_count - 1 &&
            (s->state & STATE_CLOSE_BLOCK)) {
            if (!found) {
                s->state &= ~STATE_CLOSE_BLOCK;
            }
            break;
        }
        if (!match(s, lexer, s->open_blocks[s->matched])) {
            if (is_continuation_line(s)) {
                set_matching(s, false);
            }
            break;
        }
        found = true;
        s->matched++;
    }
    if (!found) {
        if (is_continuation_line(s)) {
            return false;
        }
        s->open_block_count--;
    }
    if (found && all_matched(s) && last_block(s) == HTML_BLOCK_6) {
        // The block ends after a blank line
        mark_end(s, lexer);
        uint8_t column = s->column;
        skip_spaces(s, lexer);
        if (at_line_end(lexer)) {
            s->state |= STATE_CLOSE_BLOCK;
        }
        s->column = column;
    }
    if (all_matched(s)) {
        set_matching(s, false);
    }
    return emit(lexer, found ? BLOCK_CONTINUATION : BLOCK_CLOSE);
}

// Whether the paragraph or table goes on in the next line, which starts here.
// It ends at a blank line, and at any block that can interrupt a paragraph.
static bool is_continued(Scanner *s, TSLexer *lexer,
                         const bool *valid_symbols) {
    bool table = valid_symbols[PIPE_TABLE_LINE_ENDING];
    if (lexer->eof(lexer)) {
        return false;
    }
    // A table also ends at an indented code block, and at a line with only `|`
    if (table && s->indentation > 3) {
        return false;
    }
    if (table && lexer->lookahead == '|') {
        return !parse_lone_pipe(s, lexer);
    }
    bool interrupt_symbols[NUM_TOKEN_TYPES];
    memcpy(interrupt_symbols, paragraph_interrupt_symbols,
           sizeof(interrupt_symbols));
    // A row can look like the start of another table
    interrupt_symbols[PIPE_TABLE_START] =
        !table && !valid_symbols[NO_PIPE_TABLE];
    return !scan_line(s, lexer, interrupt_symbols);
}

static bool scan_line_ending(Scanner *s, TSLexer *lexer,
                             const bool *valid_symbols) {
    bool table = valid_symbols[PIPE_TABLE_LINE_ENDING];
    bool soft = valid_symbols[SOFT_LINE_ENDING] || table;
    if (!(soft || valid_symbols[LINE_ENDING]) || !skip_newline(s, lexer)) {
        return false;
    }
    mark_end(s, lexer);
    s->state &= ~STATE_TABLE_HEADER;
    if (soft && !(s->state & STATE_CLOSE_BLOCK)) {
        // Look at the next line to see whether the paragraph or table goes on
        s->simulate = true;
        s->matched = 0;
        while (!all_matched(s) &&
               match(s, lexer, s->open_blocks[s->matched])) {
            s->matched++;
        }
        bool any_matched = s->matched > 0;
        bool can_continue = !table || all_matched(s);
        s->indentation += skip_spaces(s, lexer);
        if (is_continued(s, lexer, valid_symbols) && can_continue) {
            s->matched = 0;
            s->indentation = 0;
            s->column = 0;
            set_matching(s, any_matched);
            if (table) {
                return emit(lexer, PIPE_TABLE_LINE_ENDING);
            }
            s->state |= STATE_WAS_SOFT_LINE_BREAK;
            return emit(lexer, SOFT_LINE_ENDING);
        }
        if (lexer->result_symbol == PIPE_TABLE_START) {
            s->state |= STATE_TABLE_HEADER;
        }
    }
    s->matched = 0;
    s->indentation = 0;
    s->column = 0;
    set_matching(s, s->open_block_count > 0);
    s->state &= ~STATE_WAS_SOFT_LINE_BREAK;
    return valid_symbols[LINE_ENDING] && emit(lexer, LINE_ENDING);
}

static bool scan(Scanner *s, TSLexer *lexer, const bool *valid_symbols) {
    // The grammar found that the current parse branch is invalid. Stop it with
    // a token that is never valid.
    if (valid_symbols[TRIGGER_ERROR]) {
        return emit(lexer, ERROR);
    }
    // Close the inner most block after the next line break as requested. See
    // `$._close_block` in grammar.js
    if (valid_symbols[CLOSE_BLOCK]) {
        s->state |= STATE_CLOSE_BLOCK;
        return emit(lexer, CLOSE_BLOCK);
    }
    if (lexer->eof(lexer)) {
        if (valid_symbols[TOKEN_EOF]) {
            return emit(lexer, TOKEN_EOF);
        }
        if (s->open_block_count == 0) {
            return false;
        }
        s->open_block_count--;
        return emit(lexer, BLOCK_CLOSE);
    }
    if (valid_symbols[PIPE_TABLE_EMPTY_CELL] && lexer->lookahead == '|') {
        return emit(lexer, PIPE_TABLE_EMPTY_CELL);
    }

    // Nothing is left to match or to close. An incremental parse can get here
    // from the end of the old input, which closes blocks without matching them.
    if (s->matched >= s->open_block_count) {
        set_matching(s, false);
    }
    if (s->state & STATE_MATCHING) {
        if (match_blocks(s, lexer)) {
            return true;
        }
        // A lazy continuation line is always text, or the header of a table
        if (s->state & STATE_TABLE_HEADER) {
            return scan_line(s, lexer, valid_symbols);
        }
        if (!at_line_end(lexer)) {
            mark_end(s, lexer);
            return parse_text(s, lexer, valid_symbols, lexer->lookahead);
        }
    } else {
        bool limited_symbols[NUM_TOKEN_TYPES];
        if (s->open_block_count >= MAX_OPEN_BLOCKS) {
            memcpy(limited_symbols, valid_symbols, sizeof(limited_symbols));
            for (size_t i = 0; i < sizeof(block_start_symbols) /
                                       sizeof(block_start_symbols[0]); i++) {
                limited_symbols[block_start_symbols[i]] = false;
            }
            valid_symbols = limited_symbols;
        }
        return scan_line(s, lexer, valid_symbols);
    }
    return scan_line_ending(s, lexer, valid_symbols);
}

void *tree_sitter_markdown_external_scanner_create(void) {
    return calloc(1, sizeof(Scanner));
}

bool tree_sitter_markdown_external_scanner_scan(void *payload, TSLexer *lexer,
                                                const bool *valid_symbols) {
    Scanner *s = (Scanner *)payload;
    s->simulate = false;
    return scan(s, lexer, valid_symbols);
}

unsigned tree_sitter_markdown_external_scanner_serialize(void *payload,
                                                         char *buffer) {
    Scanner *s = (Scanner *)payload;
    unsigned length = offsetof(Scanner, open_blocks) + s->open_block_count;
    memcpy(buffer, s, length);
    return length;
}

void tree_sitter_markdown_external_scanner_deserialize(void *payload,
                                                       const char *buffer,
                                                       unsigned length) {
    Scanner *s = (Scanner *)payload;
    memset(s, 0, offsetof(Scanner, open_blocks));
    if (length > 0) {
        memcpy(s, buffer, length);
    }
}

void tree_sitter_markdown_external_scanner_destroy(void *payload) {
    free(payload);
}
