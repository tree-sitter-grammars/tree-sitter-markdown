#include "tree_sitter/alloc.h"
#include "tree_sitter/array.h"
#include "tree_sitter/parser.h"
#include <string.h>

// For explanation of the tokens see grammar.js
typedef enum {
    TEXT,
    PLAN,
    EMPHASIS_OPEN,
    EMPHASIS_CLOSE,
    STRONG_EMPHASIS_OPEN,
    STRONG_EMPHASIS_CLOSE,
    STRIKETHROUGH_OPEN,
    STRIKETHROUGH_CLOSE,
    DOUBLE_STRIKETHROUGH_OPEN,
    DOUBLE_STRIKETHROUGH_CLOSE,
    SECOND_DELIMITER,
    CODE_SPAN_OPEN,
    CODE_SPAN_CLOSE,
    LATEX_OPEN,
    LATEX_CLOSE,
    BACKSLASH_ESCAPE,
    MAYBE_ENTITY_REFERENCE,
    NUMERIC_CHARACTER_REFERENCE,
    URI_AUTOLINK,
    EMAIL_AUTOLINK,
    HTML_TAG,
    TAG,
    INLINE_LINK_OPEN,
    FULL_REFERENCE_LINK_OPEN,
    COLLAPSED_REFERENCE_LINK_OPEN,
    SHORTCUT_LINK_OPEN,
    INLINE_IMAGE_OPEN,
    FULL_REFERENCE_IMAGE_OPEN,
    COLLAPSED_REFERENCE_IMAGE_OPEN,
    SHORTCUT_IMAGE_OPEN,
    WIKI_LINK_OPEN,
    LEFT_BRACKET,
    RIGHT_BRACKET,
    LEFT_PARENTHESIS,
    RIGHT_PARENTHESIS,
    LESS_THAN,
    GREATER_THAN,
    DOUBLE_QUOTE,
    SINGLE_QUOTE,
    PIPE,
    BACKSLASH,
    DESTINATION_TEXT,
    WHITESPACE,
    TRAILING_SPACES,
    NEWLINE,
    UNCLOSED,
} TokenType;

// The scanner finds all nodes when it is asked for a `PLAN`, at the start of
// the text, and then only has to emit one token after the other. These are
// saved in the state of the scanner as a sequence of entries. An entry is the
// type of the token and its length, or for a `PLAN` the character before it, as
// a number of variable size, with 7 bits in each byte.
//
// If there are too many tokens, the last entry is another `PLAN`. It is never
// inside of a node, so the scanner can start again there. A node that has too
// many tokens by itself is read as text, but the nodes inside of it are not.
#define MAX_SIZE TREE_SITTER_SERIALIZATION_BUFFER_SIZE
#define MAX_ENTRY_SIZE 6

// The number of characters to read at once
#define BLOCK_SIZE 256

typedef struct {
    uint16_t position;
    uint16_t size;
    uint8_t entries[MAX_SIZE];
} Scanner;

// A token that starts at some character. Everything between tokens is text.
typedef struct {
    uint8_t type;
    uint32_t length;
    // The node the token is a part of, or 0 if it is a node by itself
    uint32_t node;
} Token;

typedef struct {
    uint32_t end;
    bool is_text;
} Node;

// See https://spec.commonmark.org/0.31.2/#delimiter-stack
typedef struct {
    int32_t character;
    uint32_t start;
    // The number of characters that are left, and that there were
    uint32_t length;
    uint32_t original_length;
    bool can_open;
    bool can_close;
    // Indices in the array of delimiters, or -1
    int32_t previous;
    int32_t next;
} Delimiter;

typedef struct {
    uint32_t start;
    bool is_image;
    bool is_active;
    // The number of delimiters before the bracket
    int32_t delimiter;
} Bracket;

typedef struct {
    bool strikethrough;
    bool latex;
    bool tag;
    bool wiki_link;
} Extensions;

typedef struct {
    Extensions extensions;
    // The character before the text, or a space
    int32_t previous;
    TSLexer *lexer;
    // The characters that were read so far, and the token that starts at each
    Array(int32_t) characters;
    Array(Token) tokens;
    uint32_t token_count;
    Array(Node) nodes;
    Array(Delimiter) delimiters;
    int32_t last_delimiter;
    Array(Bracket) brackets;
    // Bit n is set if there are no more runs of n + 1 backticks or dollar signs
    uint32_t no_backticks;
    uint32_t no_dollars;
    // Whether there are no more ends of `<?`, `<!--`, `<!A` and `<![CDATA[`
    bool no_html_end[4];
} Text;

typedef struct {
    uint32_t start;
    uint32_t end;
} Range;

// The part of an inline link after the text, e.g. `(<destination> "title")`.
// The ranges include the delimiters.
typedef struct {
    Range destination;
    Range title;
    uint32_t end;
} Resource;

// Unicode characters in the categories P and S, for Unicode 17. Gaps that only
// consist of unassigned characters are included.
static const struct {
    uint32_t first;
    uint32_t last;
} PUNCTUATION_RANGES[] = {
    {0xA1, 0xA9}, {0xAB, 0xAC}, {0xAE, 0xB1}, {0xB4, 0xB4}, {0xB6, 0xB8},
    {0xBB, 0xBB}, {0xBF, 0xBF}, {0xD7, 0xD7}, {0xF7, 0xF7}, {0x2C2, 0x2C5},
    {0x2D2, 0x2DF}, {0x2E5, 0x2EB}, {0x2ED, 0x2ED}, {0x2EF, 0x2FF},
    {0x375, 0x375}, {0x37E, 0x37E}, {0x384, 0x385}, {0x387, 0x387},
    {0x3F6, 0x3F6}, {0x482, 0x482}, {0x55A, 0x55F}, {0x589, 0x58F},
    {0x5BE, 0x5BE}, {0x5C0, 0x5C0}, {0x5C3, 0x5C3}, {0x5C6, 0x5C6},
    {0x5F3, 0x5F4}, {0x606, 0x60F}, {0x61B, 0x61B}, {0x61D, 0x61F},
    {0x66A, 0x66D}, {0x6D4, 0x6D4}, {0x6DE, 0x6DE}, {0x6E9, 0x6E9},
    {0x6FD, 0x6FE}, {0x700, 0x70D}, {0x7F6, 0x7F9}, {0x7FE, 0x7FF},
    {0x830, 0x83E}, {0x85E, 0x85E}, {0x888, 0x888}, {0x964, 0x965},
    {0x970, 0x970}, {0x9F2, 0x9F3}, {0x9FA, 0x9FB}, {0x9FD, 0x9FD},
    {0xA76, 0xA76}, {0xAF0, 0xAF1}, {0xB70, 0xB70}, {0xBF3, 0xBFA},
    {0xC77, 0xC77}, {0xC7F, 0xC7F}, {0xC84, 0xC84}, {0xD4F, 0xD4F},
    {0xD79, 0xD79}, {0xDF4, 0xDF4}, {0xE3F, 0xE3F}, {0xE4F, 0xE4F},
    {0xE5A, 0xE5B}, {0xF01, 0xF17}, {0xF1A, 0xF1F}, {0xF34, 0xF34},
    {0xF36, 0xF36}, {0xF38, 0xF38}, {0xF3A, 0xF3D}, {0xF85, 0xF85},
    {0xFBE, 0xFC5}, {0xFC7, 0xFDA}, {0x104A, 0x104F}, {0x109E, 0x109F},
    {0x10FB, 0x10FB}, {0x1360, 0x1368}, {0x1390, 0x1399}, {0x1400, 0x1400},
    {0x166D, 0x166E}, {0x169B, 0x169C}, {0x16EB, 0x16ED}, {0x1735, 0x1736},
    {0x17D4, 0x17D6}, {0x17D8, 0x17DB}, {0x1800, 0x180A}, {0x1940, 0x1945},
    {0x19DE, 0x19FF}, {0x1A1E, 0x1A1F}, {0x1AA0, 0x1AA6}, {0x1AA8, 0x1AAD},
    {0x1B4E, 0x1B4F}, {0x1B5A, 0x1B6A}, {0x1B74, 0x1B7F}, {0x1BFC, 0x1BFF},
    {0x1C3B, 0x1C3F}, {0x1C7E, 0x1C7F}, {0x1CC0, 0x1CC7}, {0x1CD3, 0x1CD3},
    {0x1FBD, 0x1FBD}, {0x1FBF, 0x1FC1}, {0x1FCD, 0x1FCF}, {0x1FDD, 0x1FDF},
    {0x1FED, 0x1FEF}, {0x1FFD, 0x1FFE}, {0x2010, 0x2027}, {0x2030, 0x205E},
    {0x207A, 0x207E}, {0x208A, 0x208E}, {0x20A0, 0x20C1}, {0x2100, 0x2101},
    {0x2103, 0x2106}, {0x2108, 0x2109}, {0x2114, 0x2114}, {0x2116, 0x2118},
    {0x211E, 0x2123}, {0x2125, 0x2125}, {0x2127, 0x2127}, {0x2129, 0x2129},
    {0x212E, 0x212E}, {0x213A, 0x213B}, {0x2140, 0x2144}, {0x214A, 0x214D},
    {0x214F, 0x214F}, {0x218A, 0x244A}, {0x249C, 0x24E9}, {0x2500, 0x2775},
    {0x2794, 0x2BFF}, {0x2CE5, 0x2CEA}, {0x2CF9, 0x2CFC}, {0x2CFE, 0x2CFF},
    {0x2D70, 0x2D70}, {0x2E00, 0x2E2E}, {0x2E30, 0x2FFF}, {0x3001, 0x3004},
    {0x3008, 0x3020}, {0x3030, 0x3030}, {0x3036, 0x3037}, {0x303D, 0x303F},
    {0x309B, 0x309C}, {0x30A0, 0x30A0}, {0x30FB, 0x30FB}, {0x3190, 0x3191},
    {0x3196, 0x319F}, {0x31C0, 0x31EF}, {0x3200, 0x321E}, {0x322A, 0x3247},
    {0x3250, 0x3250}, {0x3260, 0x327F}, {0x328A, 0x32B0}, {0x32C0, 0x33FF},
    {0x4DC0, 0x4DFF}, {0xA490, 0xA4C6}, {0xA4FE, 0xA4FF}, {0xA60D, 0xA60F},
    {0xA673, 0xA673}, {0xA67E, 0xA67E}, {0xA6F2, 0xA716}, {0xA720, 0xA721},
    {0xA789, 0xA78A}, {0xA828, 0xA82B}, {0xA836, 0xA839}, {0xA874, 0xA877},
    {0xA8CE, 0xA8CF}, {0xA8F8, 0xA8FA}, {0xA8FC, 0xA8FC}, {0xA92E, 0xA92F},
    {0xA95F, 0xA95F}, {0xA9C1, 0xA9CD}, {0xA9DE, 0xA9DF}, {0xAA5C, 0xAA5F},
    {0xAA77, 0xAA79}, {0xAADE, 0xAADF}, {0xAAF0, 0xAAF1}, {0xAB5B, 0xAB5B},
    {0xAB6A, 0xAB6B}, {0xABEB, 0xABEB}, {0xFB29, 0xFB29}, {0xFBB2, 0xFBD2},
    {0xFD3E, 0xFD4F}, {0xFD90, 0xFD91}, {0xFDC8, 0xFDCF}, {0xFDFC, 0xFDFF},
    {0xFE10, 0xFE19}, {0xFE30, 0xFE6B}, {0xFF01, 0xFF0F}, {0xFF1A, 0xFF20},
    {0xFF3B, 0xFF40}, {0xFF5B, 0xFF65}, {0xFFE0, 0xFFEE}, {0xFFFC, 0xFFFD},
    {0x10100, 0x10102}, {0x10137, 0x1013F}, {0x10179, 0x10189},
    {0x1018C, 0x101FC}, {0x1039F, 0x1039F}, {0x103D0, 0x103D0},
    {0x1056F, 0x1056F}, {0x10857, 0x10857}, {0x10877, 0x10878},
    {0x1091F, 0x1091F}, {0x1093F, 0x1093F}, {0x10A50, 0x10A58},
    {0x10A7F, 0x10A7F}, {0x10AC8, 0x10AC8}, {0x10AF0, 0x10AF6},
    {0x10B39, 0x10B3F}, {0x10B99, 0x10B9C}, {0x10D6E, 0x10D6E},
    {0x10D8E, 0x10D8F}, {0x10EAD, 0x10EAD}, {0x10ED0, 0x10ED8},
    {0x10F55, 0x10F59}, {0x10F86, 0x10F89}, {0x11047, 0x1104D},
    {0x110BB, 0x110BC}, {0x110BE, 0x110C1}, {0x11140, 0x11143},
    {0x11174, 0x11175}, {0x111C5, 0x111C8}, {0x111CD, 0x111CD},
    {0x111DB, 0x111DB}, {0x111DD, 0x111DF}, {0x11238, 0x1123D},
    {0x112A9, 0x112A9}, {0x113D4, 0x113D8}, {0x1144B, 0x1144F},
    {0x1145A, 0x1145D}, {0x114C6, 0x114C6}, {0x115C1, 0x115D7},
    {0x11641, 0x11643}, {0x11660, 0x1166C}, {0x116B9, 0x116B9},
    {0x1173C, 0x1173F}, {0x1183B, 0x1183B}, {0x11944, 0x11946},
    {0x119E2, 0x119E2}, {0x11A3F, 0x11A46}, {0x11A9A, 0x11A9C},
    {0x11A9E, 0x11AA2}, {0x11B00, 0x11B09}, {0x11BE1, 0x11BE1},
    {0x11C41, 0x11C45}, {0x11C70, 0x11C71}, {0x11EF7, 0x11EF8},
    {0x11F43, 0x11F4F}, {0x11FD5, 0x11FFF}, {0x12470, 0x12474},
    {0x12FF1, 0x12FF2}, {0x16A6E, 0x16A6F}, {0x16AF5, 0x16AF5},
    {0x16B37, 0x16B3F}, {0x16B44, 0x16B45}, {0x16D6D, 0x16D6F},
    {0x16E97, 0x16E9A}, {0x16FE2, 0x16FE2}, {0x1BC9C, 0x1BC9C},
    {0x1BC9F, 0x1BC9F}, {0x1CC00, 0x1CCEF}, {0x1CCFA, 0x1CEF0},
    {0x1CF50, 0x1D164}, {0x1D16A, 0x1D16C}, {0x1D183, 0x1D184},
    {0x1D18C, 0x1D1A9}, {0x1D1AE, 0x1D241}, {0x1D245, 0x1D245},
    {0x1D300, 0x1D356}, {0x1D6C1, 0x1D6C1}, {0x1D6DB, 0x1D6DB},
    {0x1D6FB, 0x1D6FB}, {0x1D715, 0x1D715}, {0x1D735, 0x1D735},
    {0x1D74F, 0x1D74F}, {0x1D76F, 0x1D76F}, {0x1D789, 0x1D789},
    {0x1D7A9, 0x1D7A9}, {0x1D7C3, 0x1D7C3}, {0x1D800, 0x1D9FF},
    {0x1DA37, 0x1DA3A}, {0x1DA6D, 0x1DA74}, {0x1DA76, 0x1DA83},
    {0x1DA85, 0x1DA8B}, {0x1E14F, 0x1E14F}, {0x1E2FF, 0x1E2FF},
    {0x1E5FF, 0x1E5FF}, {0x1E95E, 0x1E95F}, {0x1ECAC, 0x1ECAC},
    {0x1ECB0, 0x1ECB0}, {0x1ED2E, 0x1ED2E}, {0x1EEF0, 0x1F0F5},
    {0x1F10D, 0x1FBEF}, {0x1FBFA, 0x1FBFA},
};

static bool is_letter(int32_t chr) {
    return (chr >= 'a' && chr <= 'z') || (chr >= 'A' && chr <= 'Z');
}

static bool is_digit(int32_t chr) {
    return chr >= '0' && chr <= '9';
}

static bool is_alphanumeric(int32_t chr) {
    return is_letter(chr) || is_digit(chr);
}

static bool is_hex_digit(int32_t chr) {
    return is_digit(chr) || (chr >= 'a' && chr <= 'f') ||
           (chr >= 'A' && chr <= 'F');
}

static bool is_newline(int32_t chr) {
    return chr == '\n' || chr == '\r';
}

static bool is_space(int32_t chr) {
    return chr == ' ' || chr == '\t' || is_newline(chr);
}

static bool is_ascii_punctuation(int32_t chr) {
    return (chr >= '!' && chr <= '/') || (chr >= ':' && chr <= '@') ||
           (chr >= '[' && chr <= '`') || (chr >= '{' && chr <= '~');
}

// See https://spec.commonmark.org/0.31.2/#unicode-punctuation-character
static bool is_unicode_punctuation(int32_t chr) {
    if (chr < 0x80) {
        return is_ascii_punctuation(chr);
    }
    size_t low = 0;
    size_t high = sizeof(PUNCTUATION_RANGES) / sizeof(PUNCTUATION_RANGES[0]);
    while (low < high) {
        size_t middle = (low + high) / 2;
        if ((uint32_t)chr > PUNCTUATION_RANGES[middle].last) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low < sizeof(PUNCTUATION_RANGES) / sizeof(PUNCTUATION_RANGES[0]) &&
           (uint32_t)chr >= PUNCTUATION_RANGES[low].first;
}

// See https://spec.commonmark.org/0.31.2/#unicode-whitespace-character
static bool is_unicode_space(int32_t chr) {
    return is_space(chr) || chr == '\f' || chr == 0xA0 || chr == 0x1680 ||
           (chr >= 0x2000 && chr <= 0x200A) || chr == 0x202F || chr == 0x205F ||
           chr == 0x3000;
}

// Read at least up to a position, and return false if the text ends before it
static bool read_characters(Text *t, uint32_t i) {
    while (i >= t->characters.size && !t->lexer->eof(t->lexer)) {
        uint32_t size = t->characters.size;
        if (size + BLOCK_SIZE > t->characters.capacity) {
            array_reserve(&t->characters, 2 * size + BLOCK_SIZE);
            array_reserve(&t->tokens, 2 * size + BLOCK_SIZE);
        }
        uint32_t end = size + BLOCK_SIZE;
        for (; size < end && !t->lexer->eof(t->lexer); size++) {
            int32_t chr = t->lexer->lookahead;
            // See https://spec.commonmark.org/0.31.2/#insecure-characters
            t->characters.contents[size] = chr > 0 ? chr : 0xFFFD;
            t->lexer->advance(t->lexer, false);
        }
        memset(t->tokens.contents + t->tokens.size, 0,
               (size - t->tokens.size) * sizeof(Token));
        t->characters.size = size;
        t->tokens.size = size;
    }
    return i < t->characters.size;
}

static inline bool has_character(Text *t, uint32_t i) {
    return i < t->characters.size || read_characters(t, i);
}

// The character at a position, or 0 after the end of the text
static int32_t at(Text *t, uint32_t i) {
    return has_character(t, i) ? t->characters.contents[i] : 0;
}

static bool contains(const char *characters, int32_t chr) {
    for (; *characters != 0; characters++) {
        if (*characters == chr) {
            return true;
        }
    }
    return false;
}

static bool starts_with(Text *t, uint32_t i, const char *prefix) {
    for (; *prefix != 0; prefix++, i++) {
        if (at(t, i) != *prefix) {
            return false;
        }
    }
    return true;
}

static uint32_t skip_spaces(Text *t, uint32_t i) {
    while (is_space(at(t, i))) {
        i++;
    }
    return i;
}

static uint32_t skip_run(Text *t, uint32_t i) {
    int32_t chr = at(t, i);
    while (has_character(t, i) && at(t, i) == chr) {
        i++;
    }
    return i;
}

static uint32_t skip_newline(Text *t, uint32_t i) {
    return i + (at(t, i) == '\r' && at(t, i + 1) == '\n' ? 2 : 1);
}

static bool is_escape(Text *t, uint32_t i) {
    return at(t, i) == '\\' && is_ascii_punctuation(at(t, i + 1));
}

// Add a node with at least two tokens. Tokens with this node are text if the
// node cannot be used.
static uint32_t add_node(Text *t, uint32_t end) {
    Node node = {end, false};
    array_push(&t->nodes, node);
    return t->nodes.size - 1;
}

static void add_token(Text *t, TokenType type, uint32_t start, uint32_t end,
                      uint32_t node) {
    if (start < end) {
        Token token = {(uint8_t)type, end - start, node};
        t->tokens.contents[start] = token;
        t->token_count++;
    }
}

// The functions below look for something that starts at a position, and return
// where it ends, or 0 if there is no such thing.

// See
// https://spec.commonmark.org/0.31.2/#entity-and-numeric-character-references.
// The names of entities are checked by the grammar.
static uint32_t find_character_reference(Text *t, uint32_t i,
                                         TokenType *type) {
    uint32_t start = ++i;
    uint32_t max_length = UINT32_MAX;
    if (at(t, i) != '#') {
        *type = MAYBE_ENTITY_REFERENCE;
        while (is_alphanumeric(at(t, i))) {
            i++;
        }
    } else {
        *type = NUMERIC_CHARACTER_REFERENCE;
        start = ++i;
        if (at(t, i) == 'x' || at(t, i) == 'X') {
            start = ++i;
            max_length = 6;
            while (is_hex_digit(at(t, i))) {
                i++;
            }
        } else {
            max_length = 7;
            while (is_digit(at(t, i))) {
                i++;
            }
        }
    }
    return i > start && i - start <= max_length && at(t, i) == ';' ? i + 1 : 0;
}

// Add the escapes and character references in a range, and the text between
// them unless its type is `TEXT`
static void add_string(Text *t, uint32_t start, uint32_t end, TokenType text,
                       uint32_t node) {
    uint32_t text_start = start;
    uint32_t i = start;
    while (i < end) {
        TokenType type = BACKSLASH_ESCAPE;
        uint32_t token_end = is_escape(t, i) ? i + 2 : 0;
        if (at(t, i) == '&') {
            token_end = find_character_reference(t, i, &type);
        }
        if (token_end == 0) {
            i++;
            continue;
        }
        if (text != TEXT) {
            add_token(t, text, text_start, i, node);
        }
        add_token(t, type, i, token_end, 0);
        i = text_start = token_end;
    }
    if (text != TEXT) {
        add_token(t, text, text_start, end, node);
    }
}

// See https://spec.commonmark.org/0.31.2/#autolinks
static uint32_t find_autolink(Text *t, uint32_t start, TokenType *type) {
    uint32_t i = start + 1;
    if (is_letter(at(t, i))) {
        while (is_alphanumeric(at(t, i)) || at(t, i) == '+' ||
               at(t, i) == '.' || at(t, i) == '-') {
            i++;
        }
        uint32_t length = i - start - 1;
        if (at(t, i) == ':' && length >= 2 && length <= 32) {
            while (at(t, i) > ' ' && at(t, i) != 0x7F && at(t, i) != '<' &&
                   at(t, i) != '>') {
                i++;
            }
            if (at(t, i) == '>') {
                *type = URI_AUTOLINK;
                return i + 1;
            }
        }
    }

    i = start + 1;
    while (is_alphanumeric(at(t, i)) ||
           contains(".!#$%&'*+/=?^_`{|}~-", at(t, i))) {
        i++;
    }
    if (i == start + 1 || at(t, i) != '@') {
        return 0;
    }
    do {
        uint32_t label = ++i;
        while (is_alphanumeric(at(t, i)) || at(t, i) == '-') {
            i++;
        }
        if (i == label || i - label > 63 || at(t, label) == '-' ||
            at(t, i - 1) == '-') {
            return 0;
        }
    } while (at(t, i) == '.');
    *type = EMAIL_AUTOLINK;
    return at(t, i) == '>' ? i + 1 : 0;
}

// Find the end of everything that starts with `<?` or `<!`
static uint32_t find_html_end(Text *t, uint32_t i, const char *end, int kind) {
    for (; !t->no_html_end[kind] && has_character(t, i); i++) {
        if (starts_with(t, i, end)) {
            return i + (uint32_t)strlen(end);
        }
    }
    t->no_html_end[kind] = true;
    return 0;
}

// See https://spec.commonmark.org/0.31.2/#raw-html
static uint32_t find_html_tag(Text *t, uint32_t i) {
    i++;
    if (at(t, i) == '?') {
        return find_html_end(t, i + 1, "?>", 0);
    }
    if (at(t, i) == '!') {
        i++;
        if (starts_with(t, i, "-->")) {
            return i + 3;
        }
        if (starts_with(t, i, "--->")) {
            return i + 4;
        }
        if (starts_with(t, i, "--")) {
            return find_html_end(t, i + 2, "-->", 1);
        }
        if (is_letter(at(t, i))) {
            return find_html_end(t, i, ">", 2);
        }
        if (starts_with(t, i, "[CDATA[")) {
            return find_html_end(t, i + 7, "]]>", 3);
        }
        return 0;
    }

    bool is_closing = at(t, i) == '/';
    if (is_closing) {
        i++;
    }
    if (!is_letter(at(t, i))) {
        return 0;
    }
    while (is_alphanumeric(at(t, i)) || at(t, i) == '-') {
        i++;
    }
    while (!is_closing) {
        uint32_t name = skip_spaces(t, i);
        int32_t chr = at(t, name);
        if (name == i || !(is_letter(chr) || chr == '_' || chr == ':')) {
            break;
        }
        for (i = name; is_alphanumeric(chr) || chr == '_' || chr == '.' ||
                       chr == ':' || chr == '-';
             chr = at(t, i)) {
            i++;
        }
        uint32_t value = skip_spaces(t, i);
        if (at(t, value) != '=') {
            continue;
        }
        i = value = skip_spaces(t, value + 1);
        chr = at(t, i);
        if (chr == '"' || chr == '\'') {
            do {
                i++;
            } while (has_character(t, i) && at(t, i) != chr);
            i++;
        } else {
            while (has_character(t, i) && !is_space(chr) && chr != '"' &&
                   chr != '\'' && chr != '=' && chr != '<' && chr != '>' &&
                   chr != '`') {
                chr = at(t, ++i);
            }
            if (i == value) {
                return 0;
            }
        }
    }
    i = skip_spaces(t, i);
    if (!is_closing && at(t, i) == '/') {
        i++;
    }
    return at(t, i) == '>' ? i + 1 : 0;
}

// See https://help.obsidian.md/Editing+and+formatting/Tags#Tag+format. There
// has to be whitespace before the tag, unlike in `https://a.com/#anchor`.
static uint32_t find_tag(Text *t, uint32_t i) {
    if (!is_unicode_space(i > 0 ? at(t, i - 1) : t->previous)) {
        return 0;
    }
    bool is_number = true;
    for (i++;; i++) {
        int32_t chr = at(t, i);
        if (is_letter(chr) || chr == '_' || chr == '-' || chr == '/') {
            is_number = false;
        } else if (!is_digit(chr)) {
            return is_number ? 0 : i;
        }
    }
}

// Find the text of a wiki link. This is also the destination up to a `|`.
static uint32_t find_wiki_link_text(Text *t, uint32_t start,
                                    bool is_destination) {
    uint32_t i = start;
    while (has_character(t, i) && !is_newline(at(t, i)) &&
           at(t, i) != '[' && at(t, i) != ']' &&
           !(is_destination && at(t, i) == '|')) {
        i++;
    }
    return i > start ? i : 0;
}

// See https://spec.commonmark.org/0.31.2/#link-label
static uint32_t find_link_label(Text *t, uint32_t start) {
    bool is_blank = true;
    uint32_t i = start + 1;
    while (has_character(t, i) && i - start <= 1000) {
        int32_t chr = at(t, i);
        if (chr == '[') {
            return 0;
        }
        if (chr == ']') {
            return is_blank ? 0 : i + 1;
        }
        if (!is_space(chr)) {
            is_blank = false;
        }
        i += is_escape(t, i) ? 2 : 1;
    }
    return 0;
}

// See https://spec.commonmark.org/0.31.2/#link-destination
static uint32_t find_link_destination(Text *t, uint32_t i) {
    if (at(t, i) == '<') {
        i++;
        while (has_character(t, i) && at(t, i) != '>') {
            if (is_newline(at(t, i)) || at(t, i) == '<') {
                return 0;
            }
            i += is_escape(t, i) ? 2 : 1;
        }
        return has_character(t, i) ? i + 1 : 0;
    }
    int depth = 0;
    while (at(t, i) > ' ' && at(t, i) != 0x7F) {
        if (at(t, i) == '(') {
            // The same limit as in cmark
            if (++depth > 32) {
                return 0;
            }
        } else if (at(t, i) == ')' && depth-- == 0) {
            return i;
        }
        i += is_escape(t, i) ? 2 : 1;
    }
    return depth == 0 ? i : 0;
}

// See https://spec.commonmark.org/0.31.2/#link-title
static uint32_t find_link_title(Text *t, uint32_t i) {
    int32_t start = at(t, i);
    if (start != '"' && start != '\'' && start != '(') {
        return 0;
    }
    int32_t end = start == '(' ? ')' : start;
    i++;
    while (has_character(t, i) && at(t, i) != end) {
        if (start == '(' && at(t, i) == '(') {
            return 0;
        }
        i += is_escape(t, i) ? 2 : 1;
    }
    return has_character(t, i) ? i + 1 : 0;
}

// See https://spec.commonmark.org/0.31.2/#inline-link
static bool find_resource(Text *t, uint32_t i, Resource *resource) {
    memset(resource, 0, sizeof(*resource));
    i = skip_spaces(t, i + 1);
    if (at(t, i) != ')') {
        uint32_t end = find_link_destination(t, i);
        if (end == 0) {
            return false;
        }
        resource->destination.start = i;
        resource->destination.end = end;
        i = skip_spaces(t, end);
        // There has to be whitespace before the title
        uint32_t title_end = i > end ? find_link_title(t, i) : 0;
        if (title_end != 0) {
            resource->title.start = i;
            resource->title.end = title_end;
            i = skip_spaces(t, title_end);
        }
    }
    resource->end = i + 1;
    return at(t, i) == ')';
}

static void add_resource(Text *t, uint32_t start, const Resource *resource,
                         uint32_t node) {
    Range destination = resource->destination;
    Range title = resource->title;
    uint32_t i = start + 1;
    add_token(t, LEFT_PARENTHESIS, start, i, node);
    if (destination.end != 0) {
        add_token(t, WHITESPACE, i, destination.start, node);
        i = destination.end;
        if (at(t, destination.start) == '<') {
            add_token(t, LESS_THAN, destination.start, destination.start + 1,
                      node);
            add_token(t, GREATER_THAN, i - 1, i, node);
            destination.start++;
            destination.end--;
        }
        add_string(t, destination.start, destination.end, DESTINATION_TEXT,
                   node);
    }
    if (title.end != 0) {
        add_token(t, WHITESPACE, i, title.start, node);
        i = title.end;
        int32_t chr = at(t, title.start);
        TokenType open = chr == '"'    ? DOUBLE_QUOTE
                         : chr == '\'' ? SINGLE_QUOTE
                                       : LEFT_PARENTHESIS;
        TokenType close = chr == '(' ? RIGHT_PARENTHESIS : open;
        add_token(t, open, title.start, title.start + 1, node);
        add_string(t, title.start + 1, i - 1, TEXT, node);
        add_token(t, close, i - 1, i, node);
    }
    add_token(t, WHITESPACE, i, resource->end - 1, node);
    add_token(t, RIGHT_PARENTHESIS, resource->end - 1, resource->end, node);
}

static Delimiter *get_delimiter(Text *t, int32_t index) {
    return &t->delimiters.contents[index];
}

static void remove_delimiter(Text *t, int32_t index) {
    Delimiter *delimiter = get_delimiter(t, index);
    if (delimiter->previous >= 0) {
        get_delimiter(t, delimiter->previous)->next = delimiter->next;
    }
    if (delimiter->next >= 0) {
        get_delimiter(t, delimiter->next)->previous = delimiter->previous;
    } else {
        t->last_delimiter = delimiter->previous;
    }
}

// See https://spec.commonmark.org/0.31.2/#delimiter-run
static uint32_t parse_delimiter_run(Text *t, uint32_t start) {
    uint32_t end = skip_run(t, start);
    int32_t chr = at(t, start);
    uint32_t left = start;
    uint32_t right = end;
    if (chr != '~' && t->extensions.strikethrough) {
        // Look past tildes like cmark-gfm, e.g. for `a*~~b~~*`
        while (left > 0 && at(t, left - 1) == '~') {
            left--;
        }
        while (at(t, right) == '~') {
            right++;
        }
    }
    int32_t before = left > 0 ? at(t, left - 1) : t->previous;
    int32_t after = has_character(t, right) ? at(t, right) : ' ';
    bool space_before = is_unicode_space(before);
    bool space_after = is_unicode_space(after);
    bool punctuation_before = is_unicode_punctuation(before);
    bool punctuation_after = is_unicode_punctuation(after);
    bool left_flanking = !space_after && (!punctuation_after || space_before ||
                                          punctuation_before);
    bool right_flanking = !space_before && (!punctuation_before ||
                                            space_after || punctuation_after);
    Delimiter delimiter = {
        .character = chr,
        .start = start,
        .length = end - start,
        .original_length = end - start,
        .can_open = left_flanking,
        .can_close = right_flanking,
        .previous = t->last_delimiter,
        .next = -1,
    };
    if (chr == '_') {
        delimiter.can_open = left_flanking &&
                             (!right_flanking || punctuation_before);
        delimiter.can_close = right_flanking &&
                              (!left_flanking || punctuation_after);
    }
    if ((delimiter.can_open || delimiter.can_close) &&
        !(chr == '~' && delimiter.length > 2)) {
        int32_t index = (int32_t)t->delimiters.size;
        if (t->last_delimiter >= 0) {
            get_delimiter(t, t->last_delimiter)->next = index;
        }
        array_push(&t->delimiters, delimiter);
        t->last_delimiter = index;
    }
    return end;
}

// Add a node between the last characters of the opener and the first ones of
// the closer
static void add_emphasis(Text *t, Delimiter *opener, Delimiter *closer) {
    bool is_double = opener->length >= 2 && closer->length >= 2;
    uint32_t length = is_double ? 2 : 1;
    opener->length -= length;
    uint32_t start = opener->start + opener->length;
    uint32_t end = closer->start;
    closer->start += length;
    closer->length -= length;

    TokenType open = is_double ? STRONG_EMPHASIS_OPEN : EMPHASIS_OPEN;
    TokenType close = is_double ? STRONG_EMPHASIS_CLOSE : EMPHASIS_CLOSE;
    TokenType second_open = SECOND_DELIMITER;
    TokenType second_close = SECOND_DELIMITER;
    if (opener->character == '~') {
        open = is_double ? DOUBLE_STRIKETHROUGH_OPEN : STRIKETHROUGH_OPEN;
        close = STRIKETHROUGH_CLOSE;
        second_open = STRIKETHROUGH_OPEN;
        second_close = DOUBLE_STRIKETHROUGH_CLOSE;
    }
    uint32_t node = add_node(t, end + length);
    add_token(t, open, start, start + 1, node);
    add_token(t, close, end, end + 1, node);
    if (is_double) {
        add_token(t, second_open, start + 1, start + 2, node);
        add_token(t, second_close, end + 1, end + 2, node);
    }
}

// See https://spec.commonmark.org/0.31.2/#process-emphasis
static void process_emphasis(Text *t, int32_t bottom) {
    // Openers before these delimiters do not match a closer with the same
    // character, length modulo 3, and ability to open as well
    int32_t openers_bottom[3][3][2];
    for (size_t i = 0; i < 18; i++) {
        (&openers_bottom[0][0][0])[i] = bottom;
    }

    int32_t index = -1;
    for (int32_t i = t->last_delimiter; i >= bottom;
         i = get_delimiter(t, i)->previous) {
        index = i;
    }
    while (index >= 0) {
        Delimiter *closer = get_delimiter(t, index);
        int32_t next = closer->next;
        if (!closer->can_close) {
            index = next;
            continue;
        }

        uint32_t length = closer->original_length;
        bool is_tilde = closer->character == '~';
        int32_t *opener_bottom =
            &openers_bottom[is_tilde ? 2 : closer->character == '*']
                           [length % 3][closer->can_open];
        int32_t opener_index = closer->previous;
        Delimiter *opener = NULL;
        for (; opener_index >= *opener_bottom;
             opener_index = opener->previous) {
            opener = get_delimiter(t, opener_index);
            if (opener->can_open && opener->character == closer->character &&
                ((!closer->can_open && !opener->can_close) || length % 3 == 0 ||
                 (length + opener->original_length) % 3 != 0)) {
                break;
            }
        }
        if (opener_index < *opener_bottom) {
            *opener_bottom = index;
            if (!closer->can_open) {
                remove_delimiter(t, index);
            }
            index = next;
            continue;
        }

        while (closer->previous != opener_index) {
            remove_delimiter(t, closer->previous);
        }
        if (is_tilde) {
            // Like in cmark-gfm, tildes that do not have the same length close
            // each other without a strikethrough
            if (length == opener->length) {
                add_emphasis(t, opener, closer);
            }
            opener->length = 0;
            closer->length = 0;
        } else {
            add_emphasis(t, opener, closer);
        }
        if (opener->length == 0) {
            remove_delimiter(t, opener_index);
        }
        if (closer->length == 0) {
            remove_delimiter(t, index);
            index = next;
        }
    }
}

// See https://spec.commonmark.org/0.31.2/#code-spans. LaTeX works in the same
// way, but can contain escapes.
static uint32_t parse_code_span(Text *t, uint32_t start) {
    uint32_t content = skip_run(t, start);
    uint32_t length = content - start;
    bool is_latex = at(t, start) == '$';
    uint32_t *no_closer = is_latex ? &t->no_dollars : &t->no_backticks;
    uint32_t bit = length <= 32 ? (uint32_t)1 << (length - 1) : 0;
    if (*no_closer & bit) {
        return content;
    }
    uint32_t i = content;
    while (has_character(t, i)) {
        if (at(t, i) != at(t, start)) {
            i += is_latex && is_escape(t, i) ? 2 : 1;
            continue;
        }
        uint32_t end = skip_run(t, i);
        if (end - i != length) {
            i = end;
            continue;
        }
        uint32_t node = add_node(t, end);
        add_token(t, is_latex ? LATEX_OPEN : CODE_SPAN_OPEN, start, content,
                  node);
        add_token(t, is_latex ? LATEX_CLOSE : CODE_SPAN_CLOSE, i, end, node);
        for (uint32_t j = content; is_latex && j < i; j++) {
            if (is_escape(t, j)) {
                add_token(t, BACKSLASH_ESCAPE, j, j + 2, 0);
                j++;
            }
        }
        return end;
    }
    *no_closer |= bit;
    return content;
}

// Links cannot contain other links, so the brackets around one are text
static void deactivate_brackets(Text *t) {
    for (uint32_t i = t->brackets.size; i > 0; i--) {
        Bracket *bracket = array_get(&t->brackets, i - 1);
        if (!bracket->is_image) {
            if (!bracket->is_active) {
                return;
            }
            bracket->is_active = false;
        }
    }
}

static uint32_t parse_wiki_link(Text *t, uint32_t start) {
    uint32_t destination = find_wiki_link_text(t, start + 2, true);
    uint32_t end = destination;
    if (destination != 0 && at(t, destination) == '|') {
        end = find_wiki_link_text(t, destination + 1, false);
    }
    if (end == 0 || !starts_with(t, end, "]]")) {
        return 0;
    }
    uint32_t node = add_node(t, end + 2);
    add_token(t, WIKI_LINK_OPEN, start, start + 1, node);
    add_token(t, LEFT_BRACKET, start + 1, start + 2, node);
    add_token(t, DESTINATION_TEXT, start + 2, destination, node);
    if (end != destination) {
        add_token(t, PIPE, destination, destination + 1, node);
    }
    add_token(t, RIGHT_BRACKET, end, end + 1, node);
    add_token(t, RIGHT_BRACKET, end + 1, end + 2, node);
    deactivate_brackets(t);
    return end + 2;
}

static uint32_t parse_left_bracket(Text *t, uint32_t start) {
    Bracket bracket = {
        .start = start,
        .is_image = at(t, start) == '!',
        .is_active = true,
        .delimiter = (int32_t)t->delimiters.size,
    };
    array_push(&t->brackets, bracket);
    return start + (bracket.is_image ? 2 : 1);
}

// See https://spec.commonmark.org/0.31.2/#look-for-link-or-image. This does not
// know the link reference definitions, so there is one for every link label.
static uint32_t parse_right_bracket(Text *t, uint32_t i) {
    uint32_t after = i + 1;
    if (t->brackets.size == 0) {
        return after;
    }
    Bracket bracket = array_pop(&t->brackets);
    if (!bracket.is_active) {
        return after;
    }
    uint32_t left = bracket.start + (bracket.is_image ? 1 : 0);
    Resource resource;
    TokenType type;
    uint32_t end;
    if (at(t, after) == '(' && find_resource(t, after, &resource)) {
        type = INLINE_LINK_OPEN;
        end = resource.end;
    } else if (at(t, after) == '[' &&
               (end = find_link_label(t, after)) != 0) {
        type = FULL_REFERENCE_LINK_OPEN;
    } else if (find_link_label(t, left) != after) {
        return after;
    } else if (starts_with(t, after, "[]")) {
        type = COLLAPSED_REFERENCE_LINK_OPEN;
        end = after + 2;
    } else {
        type = SHORTCUT_LINK_OPEN;
        end = after;
    }

    process_emphasis(t, bracket.delimiter);
    while (t->last_delimiter >= bracket.delimiter) {
        remove_delimiter(t, t->last_delimiter);
    }
    uint32_t node = add_node(t, end);
    if (bracket.is_image) {
        add_token(t, type + INLINE_IMAGE_OPEN - INLINE_LINK_OPEN, bracket.start,
                  left, node);
        add_token(t, LEFT_BRACKET, left, left + 1, node);
    } else {
        add_token(t, type, left, left + 1, node);
        deactivate_brackets(t);
    }
    add_token(t, RIGHT_BRACKET, i, after, node);
    if (type == INLINE_LINK_OPEN) {
        add_resource(t, after, &resource, node);
    } else if (type != SHORTCUT_LINK_OPEN) {
        add_token(t, LEFT_BRACKET, after, after + 1, node);
        add_string(t, after + 1, end - 1, TEXT, node);
        add_token(t, RIGHT_BRACKET, end - 1, end, node);
    }
    return end;
}

// See https://spec.commonmark.org/0.31.2/#hard-line-breaks
static uint32_t add_hard_line_break(Text *t, TokenType type, uint32_t start,
                                    uint32_t newline) {
    uint32_t end = skip_newline(t, newline);
    uint32_t node = add_node(t, end);
    add_token(t, type, start, newline, node);
    add_token(t, NEWLINE, newline, end, node);
    return end;
}

// Parse whatever starts at a position, and return where to go on
static uint32_t parse_element(Text *t, uint32_t i) {
    int32_t chr = at(t, i);
    TokenType type = TEXT;
    uint32_t end = 0;
    switch (chr) {
        case '\\':
            if (is_newline(at(t, i + 1))) {
                return add_hard_line_break(t, BACKSLASH, i, i + 1);
            }
            type = BACKSLASH_ESCAPE;
            end = is_escape(t, i) ? i + 2 : 0;
            break;
        case ' ':
            end = skip_run(t, i);
            return end - i >= 2 && is_newline(at(t, end))
                       ? add_hard_line_break(t, TRAILING_SPACES, i, end)
                       : end;
        case '&':
            end = find_character_reference(t, i, &type);
            break;
        case '<':
            end = find_autolink(t, i, &type);
            if (end == 0) {
                type = HTML_TAG;
                end = find_html_tag(t, i);
            }
            break;
        case '#':
            type = TAG;
            end = t->extensions.tag ? find_tag(t, i) : 0;
            break;
        case '`':
            return parse_code_span(t, i);
        case '$':
            return t->extensions.latex ? parse_code_span(t, i) : i + 1;
        case '~':
            return t->extensions.strikethrough ? parse_delimiter_run(t, i)
                                               : i + 1;
        case '*':
        case '_':
            return parse_delimiter_run(t, i);
        case '!':
            return at(t, i + 1) == '[' ? parse_left_bracket(t, i) : i + 1;
        case '[':
            if (t->extensions.wiki_link && at(t, i + 1) == '[') {
                end = parse_wiki_link(t, i);
            }
            return end != 0 ? end : parse_left_bracket(t, i);
        case ']':
            return parse_right_bracket(t, i);
        default:
            break;
    }
    if (end == 0) {
        return i + 1;
    }
    add_token(t, type, i, end, 0);
    return end;
}

// Whether it is possible to start again at a position that is not inside of any
// node. This needs the whole run of delimiters, and the character before it.
static bool is_safe(Text *t, uint32_t i) {
    if (i == 0) {
        return true;
    }
    int32_t chr = at(t, i);
    int32_t previous = at(t, i - 1);
    bool is_emphasis = chr == '*' || chr == '_';
    bool is_delimiter = is_emphasis || chr == '~' || chr == '`' || chr == '$';
    return !(is_delimiter && previous == chr) &&
           !(is_emphasis && previous == '~');
}

static void add_entry(Scanner *s, TokenType type, uint32_t value) {
    s->entries[s->size++] = (uint8_t)type;
    for (; value > 0x7F; value >>= 7) {
        s->entries[s->size++] = (uint8_t)(value | 0x80);
    }
    s->entries[s->size++] = (uint8_t)value;
}

static uint32_t read_entry(Scanner *s, TokenType *type) {
    *type = (TokenType)s->entries[s->position++];
    uint32_t value = 0;
    uint8_t byte;
    int shift = 0;
    do {
        byte = s->entries[s->position++];
        value |= (uint32_t)(byte & 0x7F) << shift;
        shift += 7;
    } while (byte & 0x80 && s->position < s->size);
    return value;
}

static bool has_token(Text *t, uint32_t i) {
    const Token *token = &t->tokens.contents[i];
    return token->type != TEXT && !t->nodes.contents[token->node].is_text;
}

// Add the tokens up to a position, which is not inside of any node
static void add_entries(Scanner *s, Text *t, uint32_t end) {
    s->position = 0;
    s->size = 0;
    uint32_t i = 0;
    // The outermost node at the current position, and where it ends
    uint32_t node = 0;
    uint32_t node_end = 0;
    // The last position where it is possible to start again
    uint32_t safe = 0;
    uint16_t safe_size = 0;
    while (i < end) {
        if (i >= node_end && is_safe(t, i)) {
            safe = i;
            safe_size = s->size;
        }
        if (s->size + 2 * MAX_ENTRY_SIZE > MAX_SIZE) {
            if (safe_size < MAX_SIZE / 2 && i < node_end) {
                t->nodes.contents[node].is_text = true;
                node_end = 0;
                i = safe;
                s->size = safe_size;
                continue;
            }
            if (safe > 0) {
                i = safe;
                s->size = safe_size;
            }
            add_entry(s, PLAN, (uint32_t)at(t, i - 1));
            return;
        }

        uint32_t start = i;
        while (i < end && !has_token(t, i)) {
            i++;
        }
        if (i > start) {
            add_entry(s, TEXT, i - start);
            continue;
        }
        const Token *token = &t->tokens.contents[i];
        if (token->node != 0 && i >= node_end) {
            node = token->node;
            node_end = t->nodes.contents[node].end;
        }
        i += token->length;
        // The grammar reads the content of entity references
        add_entry(s, (TokenType)token->type,
                  token->type == MAYBE_ENTITY_REFERENCE ? 0 : token->length);
    }
    if (has_character(t, end)) {
        add_entry(s, PLAN, (uint32_t)at(t, end - 1));
    }
}

static void plan(Scanner *s, TSLexer *lexer, int32_t previous,
                 Extensions extensions) {
    Text t = {
        .extensions = extensions,
        .previous = previous,
        .lexer = lexer,
        .last_delimiter = -1,
    };
    lexer->mark_end(lexer);
    add_node(&t, 0);

    // Once there are enough tokens, stop as soon as all delimiters are
    // resolved. Otherwise, long texts would take quadratic time.
    uint32_t i = 0;
    uint32_t next_check = MAX_SIZE / 4;
    while (has_character(&t, i)) {
        i = parse_element(&t, i);
        uint32_t count = t.token_count + t.delimiters.size;
        if (count >= next_check && t.brackets.size == 0 && is_safe(&t, i)) {
            process_emphasis(&t, 0);
            if (t.last_delimiter < 0) {
                break;
            }
            next_check = 2 * count;
        }
    }
    process_emphasis(&t, 0);
    add_entries(s, &t, i);

    array_delete(&t.characters);
    array_delete(&t.tokens);
    array_delete(&t.nodes);
    array_delete(&t.delimiters);
    array_delete(&t.brackets);
}

static bool scan(Scanner *s, TSLexer *lexer, const bool *valid_symbols) {
    if (lexer->eof(lexer)) {
        return false;
    }
    TokenType type = PLAN;
    uint32_t value = ' ';
    if (s->position < s->size) {
        value = read_entry(s, &type);
    }
    if (!valid_symbols[type]) {
        return false;
    }
    lexer->result_symbol = type;
    if (type == PLAN) {
        // The opening tokens are valid as well if the extension is enabled
        Extensions extensions = {
            .strikethrough = valid_symbols[STRIKETHROUGH_OPEN],
            .latex = valid_symbols[LATEX_OPEN],
            .tag = valid_symbols[TAG],
            .wiki_link = valid_symbols[WIKI_LINK_OPEN],
        };
        plan(s, lexer, (int32_t)value, extensions);
        return true;
    }
    while (value-- > 0 && !lexer->eof(lexer)) {
        lexer->advance(lexer, false);
    }
    lexer->mark_end(lexer);
    return true;
}

void *tree_sitter_markdown_inline_external_scanner_create(void) {
    return ts_calloc(1, sizeof(Scanner));
}

bool tree_sitter_markdown_inline_external_scanner_scan(
    void *payload, TSLexer *lexer, const bool *valid_symbols) {
    return scan((Scanner *)payload, lexer, valid_symbols);
}

unsigned tree_sitter_markdown_inline_external_scanner_serialize(void *payload,
                                                                char *buffer) {
    Scanner *s = (Scanner *)payload;
    unsigned length = s->size - s->position;
    memcpy(buffer, s->entries + s->position, length);
    return length;
}

void tree_sitter_markdown_inline_external_scanner_deserialize(
    void *payload, const char *buffer, unsigned length) {
    Scanner *s = (Scanner *)payload;
    s->position = 0;
    s->size = (uint16_t)length;
    if (length > 0) {
        memcpy(s->entries, buffer, length);
    }
}

void tree_sitter_markdown_inline_external_scanner_destroy(void *payload) {
    ts_free(payload);
}
