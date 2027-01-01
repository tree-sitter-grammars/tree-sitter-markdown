/// <reference types="tree-sitter-cli/dsl" />

import html_entities from "./html_entities.json" with { type: "json" };

export const EXTENSION_DEFAULT = !process.env.NO_DEFAULT_EXTENSIONS;
export const EXTENSION_GFM = process.env.EXTENSION_GFM || EXTENSION_DEFAULT || process.env.ALL_EXTENSIONS;
export const EXTENSION_TASK_LIST = process.env.EXTENSION_TASK_LIST || EXTENSION_GFM || process.env.ALL_EXTENSIONS;
export const EXTENSION_STRIKETHROUGH = process.env.EXTENSION_STRIKETHROUGH || EXTENSION_GFM || process.env.ALL_EXTENSIONS;
export const EXTENSION_PIPE_TABLE = process.env.EXTENSION_PIPE_TABLE || EXTENSION_GFM || process.env.ALL_EXTENSIONS;
export const EXTENSION_MINUS_METADATA = process.env.EXTENSION_MINUS_METADATA || EXTENSION_DEFAULT || process.env.ALL_EXTENSIONS;
export const EXTENSION_PLUS_METADATA = process.env.EXTENSION_PLUS_METADATA || EXTENSION_DEFAULT || process.env.ALL_EXTENSIONS;
export const EXTENSION_TAGS = process.env.EXTENSION_TAGS || process.env.ALL_EXTENSIONS;
export const EXTENSION_LATEX = process.env.EXTENSION_LATEX || EXTENSION_DEFAULT || process.env.ALL_EXTENSIONS;
export const EXTENSION_WIKI_LINK = process.env.EXTENSION_WIKI_LINK || process.env.ALL_EXTENSIONS;

export const PUNCTUATION_CHARACTERS_REGEX = '!-/:-@\\[-`\\{-~';
const PUNCTUATION_CHARACTERS_ARRAY = [
    '!', '"', '#', '$', '%', '&', "'", '(', ')', '*', '+', ',', '-', '.', '/', ':', ';', '<',
    '=', '>', '?', '@', '[', '\\', ']', '^', '_', '`', '{', '|', '}', '~'
];

export const PRECEDENCE_LEVEL_LINK = 10;

/** @type {Record<string, ($: GrammarSymbols<any>) => RuleOrLiteral>} */
export const rules = {

    // A backslash escape. This can often be part of different nodes like link labels
    //
    // https://github.github.com/gfm/#backslash-escapes
    backslash_escape: $ => $._backslash_escape,
    _backslash_escape: $ => new RegExp('\\\\[' + PUNCTUATION_CHARACTERS_REGEX + ']'),

    // HTML entity and numeric character references.
    //
    // The regex for entity references are build from the html_entities.json file.
    //
    // https://github.github.com/gfm/#entity-and-numeric-character-references
    entity_reference: $ => html_entity_regex(),
    numeric_character_reference: $ => /&#([0-9]{1,7}|[xX][0-9a-fA-F]{1,6});/,

    link_label: $ => seq('[', repeat1(choice(
        $._text_inline_no_link,
        $.backslash_escape,
        $.entity_reference,
        $.numeric_character_reference,
        $._soft_line_break
    )), ']'),

    link_destination: $ => prec.dynamic(PRECEDENCE_LEVEL_LINK, seq(
        choice( // first character is not a '<'
            $._word,
            punctuation_without($, ['<', '(', ')']),
            $.backslash_escape,
            $.entity_reference,
            $.numeric_character_reference,
            $._link_destination_parenthesis
        ),
        repeat(choice(
            $._word,
            punctuation_without($, ['(', ')']),
            $.backslash_escape,
            $.entity_reference,
            $.numeric_character_reference,
            $._link_destination_parenthesis
        )),
    )),
    _link_destination_angle: $ => prec.dynamic(PRECEDENCE_LEVEL_LINK,
        seq('<', alias(repeat(
            choice(
                $._text_no_angle,
                $.backslash_escape,
                $.entity_reference,
                $.numeric_character_reference
            )),
            $.link_destination
        ), '>'),
    ),
    _link_destination_parenthesis: $ => seq('(', repeat(choice(
        $._word,
        punctuation_without($, ['(', ')']),
        $.backslash_escape,
        $.entity_reference,
        $.numeric_character_reference,
        $._link_destination_parenthesis
    )), ')'),
    _text_no_angle: $ => choice($._word, punctuation_without($, ['<', '>']), $._whitespace),
    link_title: $ => choice(
        seq('"', repeat(choice(
            $._word,
            punctuation_without($, ['"']),
            $._whitespace,
            $.backslash_escape,
            $.entity_reference,
            $.numeric_character_reference,
            seq($._soft_line_break, optional(seq($._soft_line_break, $._trigger_error)))
        )), '"'),
        seq("'", repeat(choice(
            $._word,
            punctuation_without($, ["'"]),
            $._whitespace,
            $.backslash_escape,
            $.entity_reference,
            $.numeric_character_reference,
            seq($._soft_line_break, optional(seq($._soft_line_break, $._trigger_error)))
        )), "'"),
        seq('(', repeat(choice(
            $._word,
            punctuation_without($, ['(', ')']),
            $._whitespace,
            $.backslash_escape,
            $.entity_reference,
            $.numeric_character_reference,
            seq($._soft_line_break, optional(seq($._soft_line_break, $._trigger_error)))
        )), ')'),
    ),

    _newline_token: $ => /\n|\r\n?/,
};

// Returns a rule that matches all characters that count as punctuation inside markdown, besides
// a list of excluded punctuation characters. Calling this function with a empty list as the second
// argument returns a rule that matches all punctuation.
export function punctuation_without($, chars) {
    return seq(choice(...PUNCTUATION_CHARACTERS_ARRAY.filter(c => !chars.includes(c))), optional($._last_token_punctuation));
}

// Constructs a regex that matches all html entity references.
function html_entity_regex() {
    // A file with all html entities, should be kept up to date with
    // https://html.spec.whatwg.org/multipage/entities.json
    let s = '&(';
    s += Object.keys(html_entities).map(name => name.substring(1, name.length - 1)).join('|');
    s += ');';
    return new RegExp(s);
}
