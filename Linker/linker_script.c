#include "./linker_script.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum TokenKind {
    TOKEN_EOF = 0,
    TOKEN_WORD,
    TOKEN_PUNCT,
};

struct Token {
    enum TokenKind kind;
    char text[LINKER_NAME_MAX];
    char punct;
};

struct ScriptParser {
    const char *text;
    size_t position;
    int line;
    char *error;
    size_t error_size;
    bool has_peeked;
    struct Token peeked;
};

static void script_error(struct ScriptParser *parser, const char *message) {
    if (parser->error != NULL && parser->error_size > 0 && parser->error[0] == '\0') {
        snprintf(parser->error, parser->error_size, "linker script line %d: %s", parser->line, message);
    }
}

static bool script_next_raw(struct ScriptParser *parser, struct Token *token) {
    memset(token, 0, sizeof(*token));
    for (;;) {
        while (parser->text[parser->position] == ' ' || parser->text[parser->position] == '\t'
            || parser->text[parser->position] == '\r' || parser->text[parser->position] == '\n') {
            if (parser->text[parser->position] == '\n') {
                parser->line++;
            }
            parser->position++;
        }
        if (parser->text[parser->position] == '#') {
            while (parser->text[parser->position] != '\0' && parser->text[parser->position] != '\n') {
                parser->position++;
            }
            continue;
        }
        if (parser->text[parser->position] == '/' && parser->text[parser->position + 1] == '/') {
            while (parser->text[parser->position] != '\0' && parser->text[parser->position] != '\n') {
                parser->position++;
            }
            continue;
        }
        break;
    }
    char c = parser->text[parser->position];
    if (c == '\0') {
        token->kind = TOKEN_EOF;
        return true;
    }
    if (c == '{' || c == '}' || c == '(' || c == ')' || c == ':' || c == ',' || c == ';') {
        token->kind = TOKEN_PUNCT;
        token->punct = c;
        parser->position++;
        return true;
    }
    size_t length = 0;
    while (parser->text[parser->position] != '\0') {
        c = parser->text[parser->position];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n'
            || c == '{' || c == '}' || c == '(' || c == ')' || c == ':' || c == ',' || c == ';'
            || c == '#') {
            break;
        }
        if (c == '/' && parser->text[parser->position + 1] == '/') {
            break;
        }
        if (length + 1 >= sizeof(token->text)) {
            script_error(parser, "token is too long");
            return false;
        }
        token->text[length++] = c;
        parser->position++;
    }
    token->text[length] = '\0';
    token->kind = TOKEN_WORD;
    return true;
}

static bool script_peek(struct ScriptParser *parser, struct Token *token) {
    if (!parser->has_peeked) {
        if (!script_next_raw(parser, &parser->peeked)) {
            return false;
        }
        parser->has_peeked = true;
    }
    *token = parser->peeked;
    return true;
}

static bool script_next(struct ScriptParser *parser, struct Token *token) {
    if (parser->has_peeked) {
        *token = parser->peeked;
        parser->has_peeked = false;
        return true;
    }
    return script_next_raw(parser, token);
}

static bool expect_punct(struct ScriptParser *parser, struct Token *token, char expected) {
    if (!script_next(parser, token) || token->kind != TOKEN_PUNCT || token->punct != expected) {
        script_error(parser, "unexpected token in linker script");
        return false;
    }
    return true;
}

static bool parse_number(const char *text, uint64_t *value) {
    char *end = NULL;
    unsigned long long parsed = strtoull(text, &end, 0);
    if (end == NULL || *end != '\0') {
        return false;
    }
    *value = (uint64_t)parsed;
    return true;
}

static bool add_pattern(
    struct ScriptParser *parser,
    struct LinkerOutputSection *section,
    const char *pattern
) {
    if (strlen(pattern) >= LINKER_NAME_MAX) {
        script_error(parser, "section pattern is too long");
        return false;
    }
    struct LinkerPattern *node = calloc(1, sizeof(struct LinkerPattern));
    if (node == NULL) {
        script_error(parser, "out of memory");
        return false;
    }
    snprintf(node->pattern, sizeof(node->pattern), "%s", pattern);
    if (section->patterns_tail == NULL) {
        section->patterns_head = node;
    } else {
        section->patterns_tail->next = node;
    }
    section->patterns_tail = node;
    return true;
}

static void free_expr(struct LinkerExpr *expr) {
    if (expr == NULL) {
        return;
    }
    free_expr(expr->left);
    free_expr(expr->right);
    free(expr);
}

static struct LinkerExpr *new_expr(struct ScriptParser *parser, enum LinkerExprKind kind) {
    struct LinkerExpr *expr = calloc(1, sizeof(*expr));
    if (expr == NULL) {
        script_error(parser, "out of memory");
        return NULL;
    }
    expr->kind = kind;
    return expr;
}

static struct LinkerExpr *parse_expr(struct ScriptParser *parser);

static struct LinkerExpr *parse_primary_expr(struct ScriptParser *parser) {
    struct Token token;
    if (!script_next(parser, &token)) {
        return NULL;
    }
    if (token.kind == TOKEN_PUNCT && token.punct == '(') {
        struct LinkerExpr *inner = parse_expr(parser);
        if (inner == NULL) {
            return NULL;
        }
        if (!expect_punct(parser, &token, ')')) {
            free_expr(inner);
            return NULL;
        }
        return inner;
    }
    if (token.kind != TOKEN_WORD) {
        script_error(parser, "expected expression");
        return NULL;
    }
    if (strcmp(token.text, ".") == 0) {
        return new_expr(parser, LINKER_EXPR_DOT);
    }
    bool is_addr = strcmp(token.text, "ADDR") == 0;
    bool is_size = strcmp(token.text, "SIZEOF") == 0;
    if (is_addr || is_size) {
        struct Token section;
        if (!expect_punct(parser, &token, '(')
            || !script_next(parser, &section)
            || section.kind != TOKEN_WORD
            || strlen(section.text) >= LINKER_NAME_MAX
            || !expect_punct(parser, &token, ')')) {
            if (parser->error == NULL || parser->error[0] == '\0') {
                script_error(parser, "invalid section expression");
            }
            return NULL;
        }
        struct LinkerExpr *expr = new_expr(parser, is_addr ? LINKER_EXPR_ADDR : LINKER_EXPR_SIZE);
        if (expr != NULL) {
            snprintf(expr->section, sizeof(expr->section), "%s", section.text);
        }
        return expr;
    }
    uint64_t value = 0;
    if (!parse_number(token.text, &value)) {
        script_error(parser, "invalid number in expression");
        return NULL;
    }
    struct LinkerExpr *expr = new_expr(parser, LINKER_EXPR_NUMBER);
    if (expr != NULL) {
        expr->number = value;
    }
    return expr;
}

static struct LinkerExpr *parse_expr(struct ScriptParser *parser) {
    struct LinkerExpr *left = parse_primary_expr(parser);
    if (left == NULL) {
        return NULL;
    }
    for (;;) {
        struct Token op;
        if (!script_peek(parser, &op)) {
            break;
        }
        bool is_add = op.kind == TOKEN_WORD && strcmp(op.text, "+") == 0;
        bool is_sub = op.kind == TOKEN_WORD && strcmp(op.text, "-") == 0;
        if (!is_add && !is_sub) {
            break;
        }
        script_next(parser, &op);
        struct LinkerExpr *right = parse_primary_expr(parser);
        if (right == NULL) {
            free_expr(left);
            return NULL;
        }
        struct LinkerExpr *combined = new_expr(parser, is_add ? LINKER_EXPR_ADD : LINKER_EXPR_SUB);
        if (combined == NULL) {
            free_expr(left);
            free_expr(right);
            return NULL;
        }
        combined->left = left;
        combined->right = right;
        left = combined;
    }
    return left;
}

static bool parse_assignment(
    struct ScriptParser *parser,
    struct LinkerScript *script,
    const char *name
) {
    struct Token token;
    if (strlen(name) >= LINKER_NAME_MAX) {
        script_error(parser, "symbol name is too long");
        return false;
    }
    if (!script_next(parser, &token) || token.kind != TOKEN_WORD || strcmp(token.text, "=") != 0) {
        script_error(parser, "expected '=' in symbol assignment");
        return false;
    }
    struct LinkerExpr *expr = parse_expr(parser);
    if (expr == NULL) {
        return false;
    }
    if (!script_next(parser, &token) || token.kind != TOKEN_PUNCT || token.punct != ';') {
        script_error(parser, "expected ';' after symbol assignment");
        free_expr(expr);
        return false;
    }
    struct LinkerSymbol *symbol = calloc(1, sizeof(*symbol));
    if (symbol == NULL) {
        script_error(parser, "out of memory");
        free_expr(expr);
        return false;
    }
    snprintf(symbol->name, sizeof(symbol->name), "%s", name);
    symbol->expr = expr;
    symbol->dot_anchor = script->section_count;
    if (script->symbols_tail == NULL) {
        script->symbols_head = symbol;
    } else {
        script->symbols_tail->next = symbol;
    }
    script->symbols_tail = symbol;
    return true;
}

bool linker_script_load(const char *path, struct LinkerScript *script, char *error, size_t error_size) {
    memset(script, 0, sizeof(*script));
    if (error != NULL && error_size > 0) {
        error[0] = '\0';
    }
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        if (error != NULL && error_size > 0) {
            snprintf(error, error_size, "cannot open linker script '%s'", path);
        }
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }
    long length = ftell(file);
    if (length < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }
    char *text = malloc((size_t)length + 1);
    if (text == NULL) {
        fclose(file);
        return false;
    }
    size_t received = fread(text, 1, (size_t)length, file);
    fclose(file);
    if (received != (size_t)length) {
        free(text);
        return false;
    }
    text[length] = '\0';

    struct ScriptParser parser;
    memset(&parser, 0, sizeof(parser));
    parser.text = text;
    parser.line = 1;
    parser.error = error;
    parser.error_size = error_size;

    struct Token token;
    bool success = true;
    while (success && script_next(&parser, &token) && token.kind != TOKEN_EOF) {
        if (token.kind == TOKEN_WORD && strcmp(token.text, "ENTRY") == 0) {
            if (!expect_punct(&parser, &token, '(')
                || !script_next(&parser, &token)
                || token.kind != TOKEN_WORD
                || strlen(token.text) >= sizeof(script->entry)) {
                if (parser.error != NULL && parser.error_size > 0 && parser.error[0] == '\0') {
                    script_error(&parser, "invalid ENTRY declaration");
                }
                success = false;
                break;
            }
            snprintf(script->entry, sizeof(script->entry), "%s", token.text);
            script->has_entry = true;
            if (!expect_punct(&parser, &token, ')')) {
                if (parser.error != NULL && parser.error_size > 0 && parser.error[0] == '\0') {
                    script_error(&parser, "invalid ENTRY declaration");
                }
                success = false;
                break;
            }
            continue;
        }
        if (token.kind == TOKEN_WORD && strcmp(token.text, "SECTIONS") == 0) {
            if (!expect_punct(&parser, &token, '{')) {
                success = false;
                break;
            }
            for (;;) {
                if (!script_next(&parser, &token)) {
                    success = false;
                    break;
                }
                if (token.kind == TOKEN_EOF) {
                    script_error(&parser, "unterminated SECTIONS block");
                    success = false;
                    break;
                }
                if (token.kind == TOKEN_PUNCT && token.punct == '}') {
                    break;
                }
                if (token.kind != TOKEN_WORD) {
                    script_error(&parser, "expected output section name");
                    success = false;
                    break;
                }
                {
                    struct Token next;
                    if (!script_peek(&parser, &next)) {
                        success = false;
                        break;
                    }
                    if (next.kind == TOKEN_WORD && strcmp(next.text, "=") == 0) {
                        if (!parse_assignment(&parser, script, token.text)) {
                            success = false;
                            break;
                        }
                        continue;
                    }
                }
                struct LinkerOutputSection *section = calloc(1, sizeof(struct LinkerOutputSection));
                if (section == NULL) {
                    script_error(&parser, "out of memory");
                    success = false;
                    break;
                }
                snprintf(section->name, sizeof(section->name), "%s", token.text);
                if (script->sections_tail == NULL) {
                    script->sections_head = section;
                } else {
                    script->sections_tail->next = section;
                }
                script->sections_tail = section;
                script->section_count++;
                if (!script_next(&parser, &token)) {
                    success = false;
                    break;
                }
                if (token.kind == TOKEN_PUNCT && token.punct == ':') {
                    section->auto_address = true;
                    if (!script_next(&parser, &token)) {
                        success = false;
                        break;
                    }
                } else if (token.kind == TOKEN_WORD && parse_number(token.text, &section->address)) {
                    section->auto_address = false;
                    if (!script_next(&parser, &token)) {
                        success = false;
                        break;
                    }
                    if (token.kind == TOKEN_PUNCT && token.punct == ':') {
                        if (!script_next(&parser, &token)) {
                            success = false;
                            break;
                        }
                    }
                } else {
                    script_error(&parser, "output section requires a numeric address or ':'");
                    success = false;
                    break;
                }
                if (token.kind != TOKEN_PUNCT || token.punct != '{') {
                    script_error(&parser, "expected '{' after output section header");
                    success = false;
                    break;
                }
                for (;;) {
                    if (!script_next(&parser, &token)) {
                        success = false;
                        break;
                    }
                    if (token.kind == TOKEN_EOF) {
                        script_error(&parser, "unterminated output section block");
                        success = false;
                        break;
                    }
                    if (token.kind == TOKEN_PUNCT && token.punct == '}') {
                        break;
                    }
                    if (token.kind == TOKEN_PUNCT && (token.punct == ';' || token.punct == ',')) {
                        continue;
                    }
                    if (token.kind == TOKEN_WORD && strcmp(token.text, "*") == 0) {
                        if (!expect_punct(&parser, &token, '(')
                            || !script_next(&parser, &token)
                            || token.kind != TOKEN_WORD
                            || !add_pattern(&parser, section, token.text)
                            || !expect_punct(&parser, &token, ')')) {
                            if (parser.error == NULL || parser.error[0] == '\0') {
                                script_error(&parser, "invalid input section pattern");
                            }
                            success = false;
                            break;
                        }
                        continue;
                    }
                    if (token.kind == TOKEN_PUNCT && token.punct == '(') {
                        if (!script_next(&parser, &token)
                            || token.kind != TOKEN_WORD
                            || !add_pattern(&parser, section, token.text)
                            || !expect_punct(&parser, &token, ')')) {
                            if (parser.error == NULL || parser.error[0] == '\0') {
                                script_error(&parser, "invalid input section pattern");
                            }
                            success = false;
                            break;
                        }
                        continue;
                    }
                    if (token.kind == TOKEN_WORD) {
                        if (!add_pattern(&parser, section, token.text)) {
                            success = false;
                            break;
                        }
                        continue;
                    }
                    script_error(&parser, "invalid token in output section");
                    success = false;
                    break;
                }
                if (!success) {
                    break;
                }
            }
            continue;
        }
        if (token.kind == TOKEN_WORD) {
            struct Token next;
            if (script_peek(&parser, &next)
                && next.kind == TOKEN_WORD
                && strcmp(next.text, "=") == 0) {
                if (!parse_assignment(&parser, script, token.text)) {
                    success = false;
                }
                continue;
            }
        }
        script_error(&parser, "unknown linker script directive");
        success = false;
    }
    free(text);
    if (!success) {
        linker_script_free(script);
    }
    return success;
}

void linker_script_free(struct LinkerScript *script) {
    if (script == NULL) {
        return;
    }
    struct LinkerOutputSection *section = script->sections_head;
    while (section != NULL) {
        struct LinkerOutputSection *next_section = section->next;
        struct LinkerPattern *pattern = section->patterns_head;
        while (pattern != NULL) {
            struct LinkerPattern *next_pattern = pattern->next;
            free(pattern);
            pattern = next_pattern;
        }
        free(section);
        section = next_section;
    }
    struct LinkerSymbol *symbol = script->symbols_head;
    while (symbol != NULL) {
        struct LinkerSymbol *next_symbol = symbol->next;
        free_expr(symbol->expr);
        free(symbol);
        symbol = next_symbol;
    }
    memset(script, 0, sizeof(*script));
}

bool linker_pattern_match(const char *pattern, const char *name) {
    if (pattern == NULL || name == NULL) {
        return false;
    }
    if (pattern[0] == '*') {
        return linker_pattern_match(pattern + 1, name) || (*name != '\0' && linker_pattern_match(pattern, name + 1));
    }
    if (pattern[0] == '\0') {
        return *name == '\0';
    }
    if (*name == '\0' || pattern[0] != name[0]) {
        return false;
    }
    return linker_pattern_match(pattern + 1, name + 1);
}

static bool eval_expr_rec(
    const struct LinkerExpr *expr,
    LinkerSectionLookupFn lookup,
    void *context,
    uint64_t dot,
    uint64_t *value_out
) {
    if (expr == NULL) {
        return false;
    }
    switch (expr->kind) {
    case LINKER_EXPR_NUMBER:
        *value_out = expr->number;
        return true;
    case LINKER_EXPR_DOT:
        *value_out = dot;
        return true;
    case LINKER_EXPR_ADDR:
    case LINKER_EXPR_SIZE: {
        uint64_t address = 0;
        uint64_t size = 0;
        if (!lookup(context, expr->section, &address, &size)) {
            return false;
        }
        *value_out = expr->kind == LINKER_EXPR_ADDR ? address : size;
        return true;
    }
    case LINKER_EXPR_ADD:
    case LINKER_EXPR_SUB: {
        uint64_t left = 0;
        uint64_t right = 0;
        if (!eval_expr_rec(expr->left, lookup, context, dot, &left)
            || !eval_expr_rec(expr->right, lookup, context, dot, &right)) {
            return false;
        }
        if (expr->kind == LINKER_EXPR_ADD) {
            *value_out = left + right;
            return true;
        }
        if (left < right) {
            return false;
        }
        *value_out = left - right;
        return true;
    }
    }
    return false;
}

bool linker_script_eval_expr(
    const struct LinkerExpr *expr,
    LinkerSectionLookupFn lookup,
    void *context,
    uint64_t dot,
    uint64_t *value_out
) {
    if (expr == NULL || lookup == NULL || value_out == NULL) {
        return false;
    }
    return eval_expr_rec(expr, lookup, context, dot, value_out);
}
