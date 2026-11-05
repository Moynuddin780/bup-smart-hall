#include "view/template.hpp"

#include <sys/stat.h>

#include <fstream>
#include <sstream>

#include "core/strings.hpp"

namespace view {

// ═════════════════════════════════════════════════════════════════════════════
// AST
// ═════════════════════════════════════════════════════════════════════════════
struct Expr {
    enum Kind { Const, Name, Getattr, Getitem, Slice, Call, Filter, Test, Bin, Neg, Pos, Not, And, Or, Compare, Cond,
                ListLit, TupleLit, DictLit, Concat };
    Kind kind;
    int line = 0;
    Value constant;
    std::string name;                                       // Name / attr / filter / test / binary op
    ExprP a, b, c;
    std::vector<ExprP> items;                               // args, list items, concat parts
    std::vector<std::pair<std::string, ExprP>> kwargs;
    std::vector<std::pair<ExprP, ExprP>> pairs;             // dict literal
    std::vector<std::pair<std::string, ExprP>> ops;         // compare chain
    ExprP dyn_args, dyn_kwargs;
    bool negated = false;
};

struct Node {
    enum Kind { Text, Output, If, For, Set, With, Block, Extends, Include, Import, FromImport, Macro };
    Kind kind;
    int line = 0;
    std::string text;                                       // Text / Block name / Macro name / Import alias
    ExprP expr;
    std::vector<std::pair<ExprP, NodeList>> branches;       // If (null cond = else)
    std::vector<std::string> targets;                       // For / Set
    ExprP filter;                                           // For … if …
    NodeList body, else_body;
    std::vector<std::pair<std::string, ExprP>> assigns;     // With, macro params
    std::vector<std::pair<std::string, std::string>> names; // from … import a as b
    bool with_context = true;
    bool ignore_missing = false;
};

// ═════════════════════════════════════════════════════════════════════════════
// Lexer
// ═════════════════════════════════════════════════════════════════════════════
namespace {

enum TokType { T_DATA, T_VAR_BEGIN, T_VAR_END, T_BLOCK_BEGIN, T_BLOCK_END, T_NAME, T_STRING, T_INT, T_FLOAT, T_OP, T_EOF };

struct Token {
    TokType type;
    std::string value;
    int line;
};

[[noreturn]] void syntax_error(const std::string& tpl, int line, const std::string& msg) {
    throw TemplateError(tpl + ":" + std::to_string(line) + ": " + msg);
}

bool is_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
bool is_name_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool is_name_char(char c) { return is_name_start(c) || (c >= '0' && c <= '9'); }
bool is_digit(char c) { return c >= '0' && c <= '9'; }

class Lexer {
public:
    Lexer(const std::string& src, const std::string& name) : s_(src), name_(name) {
        if (core::ends_with(s_, "\r\n")) s_.resize(s_.size() - 2);
        else if (core::ends_with(s_, "\n")) s_.pop_back();
    }

    std::vector<Token> run() {
        size_t pos = 0;
        bool lstrip_next = false;
        while (pos < s_.size()) {
            size_t open = find_open(pos);
            std::string data = s_.substr(pos, (open == std::string::npos ? s_.size() : open) - pos);
            bool rstrip = open != std::string::npos && open + 2 < s_.size() && s_[open + 2] == '-';
            if (lstrip_next) {
                size_t k = 0;
                while (k < data.size() && is_ws(data[k])) ++k;
                data.erase(0, k);
            }
            if (rstrip) {
                while (!data.empty() && is_ws(data.back())) data.pop_back();
            }
            if (!data.empty()) emit(T_DATA, data);
            line_ += count_lines(pos, open == std::string::npos ? s_.size() : open);
            if (open == std::string::npos) break;
            char kind = s_[open + 1];
            pos = open + 2 + (rstrip ? 1 : 0);
            if (kind == '#') {
                size_t close = s_.find("#}", pos);
                if (close == std::string::npos) syntax_error(name_, line_, "unclosed comment");
                lstrip_next = close > 0 && s_[close - 1] == '-';
                line_ += count_lines(pos, close);
                pos = close + 2;
                continue;
            }
            bool block = kind == '%';
            // {% raw %} … {% endraw %}
            if (block) {
                size_t p = pos;
                while (p < s_.size() && is_ws(s_[p])) ++p;
                if (s_.compare(p, 3, "raw") == 0 && (p + 3 >= s_.size() || !is_name_char(s_[p + 3]))) {
                    size_t tag_end = s_.find("%}", p);
                    size_t end_tag = s_.find("endraw", tag_end);
                    if (tag_end == std::string::npos || end_tag == std::string::npos) syntax_error(name_, line_, "unclosed raw block");
                    size_t end_open = s_.rfind("{%", end_tag);
                    size_t end_close = s_.find("%}", end_tag);
                    emit(T_DATA, s_.substr(tag_end + 2, end_open - (tag_end + 2)));
                    line_ += count_lines(pos, end_close);
                    lstrip_next = s_[end_close - 1] == '-';
                    pos = end_close + 2;
                    continue;
                }
            }
            emit(block ? T_BLOCK_BEGIN : T_VAR_BEGIN, "");
            pos = lex_inner(pos, block, lstrip_next);
        }
        emit(T_EOF, "");
        return std::move(toks_);
    }

private:
    size_t find_open(size_t from) const {
        size_t p = from;
        while ((p = s_.find('{', p)) != std::string::npos) {
            if (p + 1 < s_.size() && (s_[p + 1] == '{' || s_[p + 1] == '%' || s_[p + 1] == '#')) return p;
            ++p;
        }
        return std::string::npos;
    }
    int count_lines(size_t a, size_t b) const {
        int n = 0;
        for (size_t i = a; i < b && i < s_.size(); ++i) n += s_[i] == '\n';
        return n;
    }
    void emit(TokType t, std::string v) { toks_.push_back({t, std::move(v), line_}); }

    size_t lex_inner(size_t pos, bool block, bool& lstrip_next) {
        const char* close = block ? "%}" : "}}";
        while (true) {
            while (pos < s_.size() && is_ws(s_[pos])) {
                if (s_[pos] == '\n') ++line_;
                ++pos;
            }
            if (pos >= s_.size()) syntax_error(name_, line_, std::string("missing ") + close);
            if (s_[pos] == '-' && s_.compare(pos + 1, 2, close) == 0) {
                lstrip_next = true;
                emit(block ? T_BLOCK_END : T_VAR_END, "");
                return pos + 3;
            }
            if (s_.compare(pos, 2, close) == 0) {
                lstrip_next = false;
                emit(block ? T_BLOCK_END : T_VAR_END, "");
                return pos + 2;
            }
            char c = s_[pos];
            if (is_name_start(c)) {
                size_t e = pos;
                while (e < s_.size() && is_name_char(s_[e])) ++e;
                emit(T_NAME, s_.substr(pos, e - pos));
                pos = e;
            } else if (is_digit(c)) {
                size_t e = pos;
                while (e < s_.size() && (is_digit(s_[e]) || s_[e] == '_')) ++e;
                bool is_float = false;
                if (e + 1 < s_.size() && s_[e] == '.' && is_digit(s_[e + 1])) {
                    is_float = true;
                    ++e;
                    while (e < s_.size() && is_digit(s_[e])) ++e;
                }
                if (e < s_.size() && (s_[e] == 'e' || s_[e] == 'E')) {
                    size_t k = e + 1;
                    if (k < s_.size() && (s_[k] == '+' || s_[k] == '-')) ++k;
                    if (k < s_.size() && is_digit(s_[k])) {
                        is_float = true;
                        e = k;
                        while (e < s_.size() && is_digit(s_[e])) ++e;
                    }
                }
                std::string num = core::replace_all(s_.substr(pos, e - pos), "_", "");
                emit(is_float ? T_FLOAT : T_INT, num);
                pos = e;
            } else if (c == '"' || c == '\'') {
                std::string out;
                size_t e = pos + 1;
                while (e < s_.size() && s_[e] != c) {
                    if (s_[e] == '\\' && e + 1 < s_.size()) {
                        char n = s_[e + 1];
                        switch (n) {
                            case 'n': out += '\n'; break;
                            case 't': out += '\t'; break;
                            case 'r': out += '\r'; break;
                            case '\\': out += '\\'; break;
                            case '\'': out += '\''; break;
                            case '"': out += '"'; break;
                            case '0': out += '\0'; break;
                            default: out += '\\'; out += n; break;
                        }
                        e += 2;
                        continue;
                    }
                    if (s_[e] == '\n') ++line_;
                    out += s_[e++];
                }
                if (e >= s_.size()) syntax_error(name_, line_, "unterminated string");
                emit(T_STRING, out);
                pos = e + 1;
            } else {
                static const char* ops2[] = {"**", "//", "==", "!=", "<=", ">="};
                bool matched = false;
                for (const char* op : ops2) {
                    if (s_.compare(pos, 2, op) == 0) {
                        emit(T_OP, op);
                        pos += 2;
                        matched = true;
                        break;
                    }
                }
                if (matched) continue;
                if (std::string("+-*/%~()[]{}.,:|=<>").find(c) == std::string::npos)
                    syntax_error(name_, line_, std::string("unexpected character '") + c + "'");
                emit(T_OP, std::string(1, c));
                ++pos;
            }
        }
    }

    std::string s_;
    std::string name_;
    std::vector<Token> toks_;
    int line_ = 1;
};

// ═════════════════════════════════════════════════════════════════════════════
// Parser
// ═════════════════════════════════════════════════════════════════════════════
class Parser {
public:
    Parser(std::vector<Token> toks, std::string name) : t_(std::move(toks)), name_(std::move(name)) {}

    std::shared_ptr<Template> parse() {
        auto tpl = std::make_shared<Template>();
        tpl->name = name_;
        std::string end;
        tpl->body = parse_body({}, end);
        for (auto& n : tpl->body)
            if (n->kind == Node::Extends) {
                tpl->extends = n->expr;
                break;
            }
        collect_blocks(tpl->body, tpl->blocks);
        return tpl;
    }

private:
    static void collect_blocks(const NodeList& nodes, std::unordered_map<std::string, const Node*>& out) {
        for (auto& n : nodes) {
            if (n->kind == Node::Block && !out.count(n->text)) out[n->text] = n.get();
            collect_blocks(n->body, out);
            collect_blocks(n->else_body, out);
            for (auto& [_, b] : n->branches) collect_blocks(b, out);
        }
    }

    const Token& cur() const { return t_[i_]; }
    const Token& peek(size_t k = 1) const { return t_[std::min(i_ + k, t_.size() - 1)]; }
    Token next() { return t_[i_ < t_.size() - 1 ? i_++ : i_]; }
    bool is_op(const char* op) const { return cur().type == T_OP && cur().value == op; }
    bool is_name(const char* n) const { return cur().type == T_NAME && cur().value == n; }
    bool skip_op(const char* op) {
        if (is_op(op)) {
            ++i_;
            return true;
        }
        return false;
    }
    bool skip_name(const char* n) {
        if (is_name(n)) {
            ++i_;
            return true;
        }
        return false;
    }
    void expect_op(const char* op) {
        if (!skip_op(op)) error(std::string("expected '") + op + "', got '" + cur().value + "'");
    }
    std::string expect_name() {
        if (cur().type != T_NAME) error("expected a name, got '" + cur().value + "'");
        return next().value;
    }
    void expect(TokType t, const char* what) {
        if (cur().type != t) error(std::string("expected ") + what + ", got '" + cur().value + "'");
        ++i_;
    }
    [[noreturn]] void error(const std::string& msg) const { syntax_error(name_, cur().line, msg); }

    static std::shared_ptr<Expr> mk(Expr::Kind k, int line) {
        auto e = std::make_shared<Expr>();
        e->kind = k;
        e->line = line;
        return e;
    }
    static std::shared_ptr<Node> mkn(Node::Kind k, int line) {
        auto n = std::make_shared<Node>();
        n->kind = k;
        n->line = line;
        return n;
    }

    // ── statements ──
    NodeList parse_body(const std::vector<std::string>& end_tags, std::string& ended_by) {
        NodeList out;
        while (true) {
            const Token& tk = cur();
            if (tk.type == T_EOF) {
                if (!end_tags.empty()) error("unexpected end of template, expected '" + end_tags[0] + "'");
                return out;
            }
            if (tk.type == T_DATA) {
                auto n = mkn(Node::Text, tk.line);
                n->text = tk.value;
                out.push_back(n);
                ++i_;
            } else if (tk.type == T_VAR_BEGIN) {
                ++i_;
                auto n = mkn(Node::Output, tk.line);
                n->expr = parse_tuple(true);
                expect(T_VAR_END, "'}}'");
                out.push_back(n);
            } else if (tk.type == T_BLOCK_BEGIN) {
                const Token& tag = peek();
                if (tag.type != T_NAME) syntax_error(name_, tag.line, "expected a tag name");
                for (auto& e : end_tags)
                    if (tag.value == e) {
                        i_ += 2;   // BLOCK_BEGIN + tag name; caller parses the rest
                        ended_by = e;
                        return out;
                    }
                ++i_;
                out.push_back(parse_statement());
            } else {
                error("unexpected token '" + tk.value + "'");
            }
        }
    }

    NodeP parse_statement() {
        Token tag = next();
        const std::string& t = tag.value;
        if (t == "if") return parse_if(tag.line);
        if (t == "for") return parse_for(tag.line);
        if (t == "set") return parse_set(tag.line);
        if (t == "with") return parse_with(tag.line);
        if (t == "block") return parse_block(tag.line);
        if (t == "extends") {
            auto n = mkn(Node::Extends, tag.line);
            n->expr = parse_expression(true);
            expect(T_BLOCK_END, "'%}'");
            return n;
        }
        if (t == "include") return parse_include(tag.line);
        if (t == "import") return parse_import(tag.line);
        if (t == "from") return parse_from(tag.line);
        if (t == "macro") return parse_macro(tag.line);
        syntax_error(name_, tag.line, "unknown tag '" + t + "'");
    }

    NodeP parse_if(int line) {
        auto n = mkn(Node::If, line);
        ExprP cond = parse_expression(false);
        expect(T_BLOCK_END, "'%}'");
        while (true) {
            std::string ended;
            NodeList body = parse_body({"elif", "else", "endif"}, ended);
            n->branches.emplace_back(cond, std::move(body));
            if (ended == "elif") {
                cond = parse_expression(false);
                expect(T_BLOCK_END, "'%}'");
                continue;
            }
            if (ended == "else") {
                expect(T_BLOCK_END, "'%}'");
                std::string e2;
                NodeList eb = parse_body({"endif"}, e2);
                n->branches.emplace_back(nullptr, std::move(eb));
            }
            expect(T_BLOCK_END, "'%}'");
            break;
        }
        return n;
    }

    std::vector<std::string> parse_targets() {
        std::vector<std::string> out;
        bool paren = skip_op("(");
        out.push_back(expect_name());
        while (skip_op(",")) {
            if (cur().type != T_NAME) break;
            out.push_back(expect_name());
        }
        if (paren) expect_op(")");
        return out;
    }

    NodeP parse_for(int line) {
        auto n = mkn(Node::For, line);
        n->targets = parse_targets();
        if (!skip_name("in")) error("expected 'in'");
        n->expr = parse_tuple(false, false);
        if (skip_name("if")) n->filter = parse_expression(true);
        skip_name("recursive");
        expect(T_BLOCK_END, "'%}'");
        std::string ended;
        n->body = parse_body({"else", "endfor"}, ended);
        if (ended == "else") {
            expect(T_BLOCK_END, "'%}'");
            std::string e2;
            n->else_body = parse_body({"endfor"}, e2);
        }
        expect(T_BLOCK_END, "'%}'");
        return n;
    }

    NodeP parse_set(int line) {
        auto n = mkn(Node::Set, line);
        n->targets = parse_targets();
        if (skip_op("=")) {
            n->expr = parse_tuple(true);
            expect(T_BLOCK_END, "'%}'");
        } else {
            expect(T_BLOCK_END, "'%}'");
            std::string ended;
            n->body = parse_body({"endset"}, ended);
            expect(T_BLOCK_END, "'%}'");
        }
        return n;
    }

    NodeP parse_with(int line) {
        auto n = mkn(Node::With, line);
        while (cur().type != T_BLOCK_END) {
            if (!n->assigns.empty()) expect_op(",");
            std::string target = expect_name();
            expect_op("=");
            n->assigns.emplace_back(target, parse_expression(true));
        }
        expect(T_BLOCK_END, "'%}'");
        std::string ended;
        n->body = parse_body({"endwith"}, ended);
        expect(T_BLOCK_END, "'%}'");
        return n;
    }

    NodeP parse_block(int line) {
        auto n = mkn(Node::Block, line);
        n->text = expect_name();
        skip_name("scoped");
        skip_name("required");
        expect(T_BLOCK_END, "'%}'");
        std::string ended;
        n->body = parse_body({"endblock"}, ended);
        if (cur().type == T_NAME) ++i_;
        expect(T_BLOCK_END, "'%}'");
        return n;
    }

    void parse_context_flag(Node& n, bool dflt) {
        n.with_context = dflt;
        if (is_name("with") && peek().type == T_NAME && peek().value == "context") {
            i_ += 2;
            n.with_context = true;
        } else if (is_name("without") && peek().type == T_NAME && peek().value == "context") {
            i_ += 2;
            n.with_context = false;
        }
    }

    NodeP parse_include(int line) {
        auto n = mkn(Node::Include, line);
        n->expr = parse_expression(true);
        if (is_name("ignore") && peek().type == T_NAME && peek().value == "missing") {
            i_ += 2;
            n->ignore_missing = true;
        }
        parse_context_flag(*n, true);
        expect(T_BLOCK_END, "'%}'");
        return n;
    }

    NodeP parse_import(int line) {
        auto n = mkn(Node::Import, line);
        n->expr = parse_expression(true);
        if (!skip_name("as")) error("expected 'as'");
        n->text = expect_name();
        parse_context_flag(*n, false);
        expect(T_BLOCK_END, "'%}'");
        return n;
    }

    NodeP parse_from(int line) {
        auto n = mkn(Node::FromImport, line);
        n->expr = parse_expression(true);
        if (!skip_name("import")) error("expected 'import'");
        n->with_context = false;
        while (true) {
            if ((is_name("with") || is_name("without")) && peek().type == T_NAME && peek().value == "context") {
                parse_context_flag(*n, false);
                break;
            }
            std::string nm = expect_name();
            std::string alias = nm;
            if (skip_name("as")) alias = expect_name();
            n->names.emplace_back(nm, alias);
            if (!skip_op(",")) {
                parse_context_flag(*n, false);
                break;
            }
        }
        expect(T_BLOCK_END, "'%}'");
        return n;
    }

    NodeP parse_macro(int line) {
        auto n = mkn(Node::Macro, line);
        n->text = expect_name();
        expect_op("(");
        while (!is_op(")")) {
            if (!n->assigns.empty()) expect_op(",");
            if (is_op(")")) break;
            std::string p = expect_name();
            ExprP dflt;
            if (skip_op("=")) dflt = parse_expression(true);
            n->assigns.emplace_back(p, dflt);
        }
        expect_op(")");
        expect(T_BLOCK_END, "'%}'");
        std::string ended;
        n->body = parse_body({"endmacro"}, ended);
        if (cur().type == T_NAME) ++i_;
        expect(T_BLOCK_END, "'%}'");
        return n;
    }

    // ── expressions ──
    ExprP parse_tuple(bool with_condexpr, bool allow_empty = false) {
        int line = cur().line;
        std::vector<ExprP> items;
        bool trailing_comma = false;
        while (true) {
            if (!items.empty()) {
                if (!skip_op(",")) break;
                trailing_comma = true;
            }
            if (cur().type == T_BLOCK_END || cur().type == T_VAR_END || is_op(")") || is_name("in") || is_name("if"))
                break;
            items.push_back(parse_expression(with_condexpr));
            trailing_comma = false;
        }
        if (items.size() == 1 && !trailing_comma) return items[0];
        if (items.empty() && !allow_empty) error("expected an expression");
        auto t = mk(Expr::TupleLit, line);
        t->items = std::move(items);
        return t;
    }

    ExprP parse_expression(bool with_condexpr) {
        ExprP e = parse_or();
        if (!with_condexpr) return e;
        while (is_name("if")) {
            int line = cur().line;
            ++i_;
            ExprP test = parse_or();
            ExprP otherwise;
            if (skip_name("else")) otherwise = parse_expression(true);
            auto c = mk(Expr::Cond, line);
            c->a = test;
            c->b = e;
            c->c = otherwise;
            e = c;
        }
        return e;
    }

    ExprP parse_or() {
        ExprP l = parse_and();
        while (is_name("or")) {
            int line = cur().line;
            ++i_;
            auto e = mk(Expr::Or, line);
            e->a = l;
            e->b = parse_and();
            l = e;
        }
        return l;
    }

    ExprP parse_and() {
        ExprP l = parse_not();
        while (is_name("and")) {
            int line = cur().line;
            ++i_;
            auto e = mk(Expr::And, line);
            e->a = l;
            e->b = parse_not();
            l = e;
        }
        return l;
    }

    ExprP parse_not() {
        if (is_name("not")) {
            int line = cur().line;
            ++i_;
            auto e = mk(Expr::Not, line);
            e->a = parse_not();
            return e;
        }
        return parse_compare();
    }

    ExprP parse_compare() {
        int line = cur().line;
        ExprP l = parse_math1();
        std::vector<std::pair<std::string, ExprP>> ops;
        while (true) {
            if (cur().type == T_OP && (cur().value == "==" || cur().value == "!=" || cur().value == "<" ||
                                       cur().value == ">" || cur().value == "<=" || cur().value == ">=")) {
                std::string op = next().value;
                ops.emplace_back(op, parse_math1());
            } else if (is_name("in")) {
                ++i_;
                ops.emplace_back("in", parse_math1());
            } else if (is_name("not") && peek().type == T_NAME && peek().value == "in") {
                i_ += 2;
                ops.emplace_back("notin", parse_math1());
            } else break;
        }
        if (ops.empty()) return l;
        auto e = mk(Expr::Compare, line);
        e->a = l;
        e->ops = std::move(ops);
        return e;
    }

    ExprP binop(const std::string& op, ExprP l, ExprP r, int line) {
        auto e = mk(Expr::Bin, line);
        e->name = op;
        e->a = l;
        e->b = r;
        return e;
    }

    ExprP parse_math1() {
        ExprP l = parse_concat();
        while (is_op("+") || is_op("-")) {
            int line = cur().line;
            std::string op = next().value;
            l = binop(op, l, parse_concat(), line);
        }
        return l;
    }

    ExprP parse_concat() {
        int line = cur().line;
        std::vector<ExprP> parts{parse_math2()};
        while (skip_op("~")) parts.push_back(parse_math2());
        if (parts.size() == 1) return parts[0];
        auto e = mk(Expr::Concat, line);
        e->items = std::move(parts);
        return e;
    }

    ExprP parse_math2() {
        ExprP l = parse_pow();
        while (is_op("*") || is_op("/") || is_op("//") || is_op("%")) {
            int line = cur().line;
            std::string op = next().value;
            l = binop(op, l, parse_pow(), line);
        }
        return l;
    }

    ExprP parse_pow() {
        ExprP l = parse_unary(true);
        while (is_op("**")) {
            int line = cur().line;
            ++i_;
            l = binop("**", l, parse_unary(true), line);
        }
        return l;
    }

    ExprP parse_unary(bool with_filter) {
        int line = cur().line;
        ExprP node;
        if (is_op("-")) {
            ++i_;
            auto e = mk(Expr::Neg, line);
            e->a = parse_unary(false);
            node = e;
        } else if (is_op("+")) {
            ++i_;
            auto e = mk(Expr::Pos, line);
            e->a = parse_unary(false);
            node = e;
        } else {
            node = parse_primary();
        }
        node = parse_postfix(node);
        if (with_filter) node = parse_filter_expr(node);
        return node;
    }

    ExprP parse_primary() {
        const Token& tk = cur();
        int line = tk.line;
        if (tk.type == T_NAME) {
            std::string v = next().value;
            auto e = mk(Expr::Const, line);
            if (v == "true" || v == "True") e->constant = Value(true);
            else if (v == "false" || v == "False") e->constant = Value(false);
            else if (v == "none" || v == "None") e->constant = Value::none();
            else {
                e->kind = Expr::Name;
                e->name = v;
            }
            return e;
        }
        if (tk.type == T_STRING) {
            std::string s;
            while (cur().type == T_STRING) s += next().value;
            auto e = mk(Expr::Const, line);
            e->constant = Value(s);
            return e;
        }
        if (tk.type == T_INT) {
            auto e = mk(Expr::Const, line);
            e->constant = Value(static_cast<int64_t>(std::stoll(next().value)));
            return e;
        }
        if (tk.type == T_FLOAT) {
            auto e = mk(Expr::Const, line);
            e->constant = Value(std::stod(next().value));
            return e;
        }
        if (is_op("(")) {
            ++i_;
            if (skip_op(")")) {
                auto e = mk(Expr::TupleLit, line);
                return e;
            }
            ExprP inner = parse_tuple(true);
            expect_op(")");
            return inner;
        }
        if (is_op("[")) {
            ++i_;
            auto e = mk(Expr::ListLit, line);
            while (!is_op("]")) {
                if (!e->items.empty()) expect_op(",");
                if (is_op("]")) break;
                e->items.push_back(parse_expression(true));
            }
            expect_op("]");
            return e;
        }
        if (is_op("{")) {
            ++i_;
            auto e = mk(Expr::DictLit, line);
            while (!is_op("}")) {
                if (!e->pairs.empty()) expect_op(",");
                if (is_op("}")) break;
                ExprP k = parse_expression(true);
                expect_op(":");
                e->pairs.emplace_back(k, parse_expression(true));
            }
            expect_op("}");
            return e;
        }
        error("unexpected '" + tk.value + "'");
    }

    ExprP parse_postfix(ExprP node) {
        while (true) {
            int line = cur().line;
            if (is_op(".")) {
                ++i_;
                if (cur().type == T_NAME) {
                    auto e = mk(Expr::Getattr, line);
                    e->a = node;
                    e->name = next().value;
                    node = e;
                } else if (cur().type == T_INT) {
                    auto e = mk(Expr::Getitem, line);
                    e->a = node;
                    auto k = mk(Expr::Const, line);
                    k->constant = Value(static_cast<int64_t>(std::stoll(next().value)));
                    e->b = k;
                    node = e;
                } else error("expected attribute name");
            } else if (is_op("[")) {
                ++i_;
                ExprP start, stop, step;
                bool is_slice = false;
                if (!is_op(":")) start = parse_expression(true);
                if (skip_op(":")) {
                    is_slice = true;
                    if (!is_op("]") && !is_op(":")) stop = parse_expression(true);
                    if (skip_op(":") && !is_op("]")) step = parse_expression(true);
                }
                expect_op("]");
                if (is_slice) {
                    auto e = mk(Expr::Slice, line);
                    e->a = node;
                    e->items = {start, stop, step};
                    node = e;
                } else {
                    auto e = mk(Expr::Getitem, line);
                    e->a = node;
                    e->b = start;
                    node = e;
                }
            } else if (is_op("(")) {
                node = parse_call(node);
            } else break;
        }
        return node;
    }

    void parse_args(Expr& e) {
        expect_op("(");
        bool first = true;
        while (!is_op(")")) {
            if (!first) expect_op(",");
            first = false;
            if (is_op(")")) break;
            if (skip_op("**")) e.dyn_kwargs = parse_expression(true);
            else if (skip_op("*")) e.dyn_args = parse_expression(true);
            else if (cur().type == T_NAME && peek().type == T_OP && peek().value == "=") {
                std::string k = next().value;
                ++i_;
                e.kwargs.emplace_back(k, parse_expression(true));
            } else e.items.push_back(parse_expression(true));
        }
        expect_op(")");
    }

    ExprP parse_call(ExprP node) {
        auto e = mk(Expr::Call, cur().line);
        e->a = node;
        parse_args(*e);
        return e;
    }

    ExprP parse_filter_expr(ExprP node) {
        while (true) {
            int line = cur().line;
            if (is_op("|")) {
                ++i_;
                auto e = mk(Expr::Filter, line);
                e->a = node;
                e->name = expect_name();
                while (is_op(".") && peek().type == T_NAME) {
                    ++i_;
                    e->name += "." + next().value;
                }
                if (is_op("(")) parse_args(*e);
                node = e;
            } else if (is_name("is")) {
                ++i_;
                auto e = mk(Expr::Test, line);
                e->a = node;
                if (skip_name("not")) e->negated = true;
                e->name = expect_name();
                if (is_op("(")) parse_args(*e);
                else if ((cur().type == T_NAME || cur().type == T_STRING || cur().type == T_INT || cur().type == T_FLOAT ||
                          is_op("(") || is_op("[") || is_op("{")) &&
                         !(is_name("else") || is_name("or") || is_name("and") || is_name("if") || is_name("in") ||
                           is_name("not"))) {
                    e->items.push_back(parse_postfix(parse_primary()));
                }
                node = e;
            } else if (is_op("(")) {
                node = parse_call(node);
            } else break;
        }
        return node;
    }

    std::vector<Token> t_;
    size_t i_ = 0;
    std::string name_;
};

// ═════════════════════════════════════════════════════════════════════════════
// Evaluator
// ═════════════════════════════════════════════════════════════════════════════
struct BlockRef {
    const Node* node;
    TemplateP tpl;
};

struct RenderState {
    Environment* env;
    FrameP ctx;
    std::unordered_map<std::string, std::vector<BlockRef>> blocks;
    TemplateP cur;                       // template whose nodes are executing (errors, macros)
};

class LoopObject : public Object {
public:
    LoopObject(size_t i, size_t n) : i_(i), n_(n) {}
    Value attr(std::string_view name) const override {
        if (name == "index") return Value(static_cast<int64_t>(i_ + 1));
        if (name == "index0") return Value(static_cast<int64_t>(i_));
        if (name == "first") return Value(i_ == 0);
        if (name == "last") return Value(i_ + 1 == n_);
        if (name == "length") return Value(static_cast<int64_t>(n_));
        if (name == "revindex") return Value(static_cast<int64_t>(n_ - i_));
        if (name == "revindex0") return Value(static_cast<int64_t>(n_ - i_ - 1));
        if (name == "cycle") {
            size_t i = i_;
            return Value::function("cycle", [i](const CallArgs& a) {
                if (a.pos.empty()) return Value();
                return a.pos[i % a.pos.size()];
            });
        }
        return Value();
    }
    std::string type_name() const override { return "LoopContext"; }

private:
    size_t i_, n_;
};

class ModuleObject : public Object {
public:
    explicit ModuleObject(FrameP f) : f_(std::move(f)) {}
    Value attr(std::string_view name) const override {
        auto it = f_->vars.find(std::string(name));
        return it == f_->vars.end() ? Value() : it->second;
    }
    std::string type_name() const override { return "TemplateModule"; }

private:
    FrameP f_;
};

void exec(const NodeList& nodes, const FrameP& frame, std::string* out, RenderState& st);
Value eval(const Expr& e, const FrameP& frame, RenderState& st);
void render_chain(const TemplateP& tpl, RenderState& st, std::string& out);

[[noreturn]] void rethrow_at(const std::string& tpl, int line, const std::exception& ex) {
    std::string msg = ex.what();
    if (msg.find(".html:") != std::string::npos) throw TemplateError(msg);
    throw TemplateError(tpl + ":" + std::to_string(line) + ": " + msg);
}

CallArgs eval_args(const Expr& e, const FrameP& frame, RenderState& st) {
    CallArgs a;
    for (auto& x : e.items) a.pos.push_back(eval(*x, frame, st));
    for (auto& [k, x] : e.kwargs) a.kw.emplace_back(k, eval(*x, frame, st));
    if (e.dyn_args)
        for (auto& x : py_iterate(eval(*e.dyn_args, frame, st))) a.pos.push_back(x);
    if (e.dyn_kwargs) {
        Value d = eval(*e.dyn_kwargs, frame, st);
        if (d.is_dict())
            for (auto& [k, v] : d.dict()->entries) a.kw.emplace_back(k.to_string(), v);
    }
    return a;
}

Value slice(const Value& v, const Value& start, const Value& stop, const Value& step) {
    int64_t n = py_len(v);
    int64_t st = step.is_null() ? 1 : step.as_int();
    if (st == 0) throw TemplateError("slice step cannot be zero");
    auto norm = [n](const Value& x, int64_t dflt) {
        if (x.is_null()) return dflt;
        int64_t i = x.as_int();
        if (i < 0) i += n;
        return std::max<int64_t>(-1, std::min(i, n));
    };
    int64_t a = norm(start, st > 0 ? 0 : n - 1), b = norm(stop, st > 0 ? n : -1);
    if (st > 0) a = std::max<int64_t>(a, 0);
    if (v.is_str() && st == 1) {
        std::string r = core::u8_slice(v.str(), a, std::max(a, b));
        return v.is_markup() ? Value::safe(r) : Value(r);
    }
    Value::List src = py_iterate(v), out;
    if (st > 0)
        for (int64_t i = a; i < b; i += st) out.push_back(src[static_cast<size_t>(i)]);
    else
        for (int64_t i = std::min(a, n - 1); i > b; i += st) out.push_back(src[static_cast<size_t>(i)]);
    if (v.is_str()) {
        std::string r;
        for (auto& x : out) r += x.str();
        return Value(r);
    }
    return v.is_tuple() ? Value::tuple(std::move(out)) : Value(std::move(out));
}

bool compare(const std::string& op, const Value& l, const Value& r) {
    if (op == "==") return py_eq(l, r);
    if (op == "!=") return !py_eq(l, r);
    if (op == "<") return py_lt(l, r);
    if (op == ">") return py_lt(r, l);
    if (op == "<=") return py_lt(l, r) || py_eq(l, r);
    if (op == ">=") return py_lt(r, l) || py_eq(l, r);
    if (op == "in") return py_in(l, r);
    if (op == "notin") return !py_in(l, r);
    throw TemplateError("unknown operator " + op);
}

Value eval(const Expr& e, const FrameP& frame, RenderState& st) {
    switch (e.kind) {
        case Expr::Const: return e.constant;
        case Expr::Name: {
            const Value* v = frame->lookup(e.name);
            return v ? *v : Value();
        }
        case Expr::Getattr: return get_attr(eval(*e.a, frame, st), e.name);
        case Expr::Getitem: return get_item(eval(*e.a, frame, st), eval(*e.b, frame, st));
        case Expr::Slice: {
            Value v = eval(*e.a, frame, st);
            auto opt = [&](const ExprP& x) { return x ? eval(*x, frame, st) : Value::none(); };
            return slice(v, opt(e.items[0]), opt(e.items[1]), opt(e.items[2]));
        }
        case Expr::Call: {
            Value fn = eval(*e.a, frame, st);
            return call(fn, eval_args(e, frame, st));
        }
        case Expr::Filter: {
            Value input = eval(*e.a, frame, st);
            return st.env->apply_filter(e.name, input, eval_args(e, frame, st));
        }
        case Expr::Test: {
            Value input = eval(*e.a, frame, st);
            const TestFn* t = st.env->test(e.name);
            if (!t) throw TemplateError("no test named '" + e.name + "'");
            bool r = (*t)(input, eval_args(e, frame, st));
            return Value(e.negated ? !r : r);
        }
        case Expr::Bin: {
            Value l = eval(*e.a, frame, st), r = eval(*e.b, frame, st);
            const std::string& op = e.name;
            if (op == "+") return py_add(l, r);
            if (op == "-") return py_sub(l, r);
            if (op == "*") return py_mul(l, r);
            if (op == "/") return py_div(l, r);
            if (op == "//") return py_floordiv(l, r);
            if (op == "%") return py_mod(l, r);
            if (op == "**") return py_pow(l, r);
            throw TemplateError("unknown operator " + op);
        }
        case Expr::Neg: return py_neg(eval(*e.a, frame, st));
        case Expr::Pos: return eval(*e.a, frame, st);
        case Expr::Not: return Value(!eval(*e.a, frame, st).truthy());
        case Expr::And: {
            Value l = eval(*e.a, frame, st);
            return l.truthy() ? eval(*e.b, frame, st) : l;
        }
        case Expr::Or: {
            Value l = eval(*e.a, frame, st);
            return l.truthy() ? l : eval(*e.b, frame, st);
        }
        case Expr::Compare: {
            Value l = eval(*e.a, frame, st);
            for (auto& [op, rx] : e.ops) {
                Value r = eval(*rx, frame, st);
                if (!compare(op, l, r)) return Value(false);
                l = r;
            }
            return Value(true);
        }
        case Expr::Cond:
            if (eval(*e.a, frame, st).truthy()) return eval(*e.b, frame, st);
            return e.c ? eval(*e.c, frame, st) : Value();
        case Expr::ListLit: {
            Value::List out;
            for (auto& x : e.items) out.push_back(eval(*x, frame, st));
            return Value(std::move(out));
        }
        case Expr::TupleLit: {
            Value::List out;
            for (auto& x : e.items) out.push_back(eval(*x, frame, st));
            return Value::tuple(std::move(out));
        }
        case Expr::DictLit: {
            auto d = std::make_shared<Dict>();
            for (auto& [k, v] : e.pairs) d->set(eval(*k, frame, st), eval(*v, frame, st));
            return Value(d);
        }
        case Expr::Concat: {
            std::vector<Value> parts;
            bool any_markup = false;
            for (auto& x : e.items) {
                parts.push_back(eval(*x, frame, st));
                any_markup |= parts.back().is_markup();
            }
            std::string s;
            for (auto& p : parts) s += any_markup ? escape_value(p) : p.to_string();
            return any_markup ? Value::safe(s) : Value(s);
        }
    }
    return Value();
}

void assign(const FrameP& frame, const std::vector<std::string>& targets, const Value& v) {
    if (targets.size() == 1) {
        frame->vars[targets[0]] = v;
        return;
    }
    Value::List items = py_iterate(v);
    if (items.size() != targets.size())
        throw TemplateError("cannot unpack " + std::to_string(items.size()) + " values into " + std::to_string(targets.size()));
    for (size_t i = 0; i < targets.size(); ++i) frame->vars[targets[i]] = items[i];
}

FrameP eval_module(const TemplateP& tpl, const FrameP& parent, RenderState& st) {
    auto mf = std::make_shared<Frame>();
    mf->parent = parent;
    RenderState ms{st.env, mf, {}, tpl};
    exec(tpl->body, mf, nullptr, ms);
    return mf;
}

void define_macro(const Node& n, const FrameP& frame, RenderState& st) {
    Environment* env = st.env;
    TemplateP keep = st.cur;             // keeps the AST (and `node`) alive while the macro value lives
    const Node* node = &n;
    FrameP def = frame;
    frame->vars[n.text] = Value::function(n.text, [env, keep, node, def](const CallArgs& args) {
        auto cf = std::make_shared<Frame>();
        cf->parent = def;
        RenderState ms{env, def, {}, keep};
        for (size_t i = 0; i < node->assigns.size(); ++i) {
            const auto& [pname, dflt] = node->assigns[i];
            if (const Value* v = args.find(i, pname)) cf->vars[pname] = *v;
            else cf->vars[pname] = dflt ? eval(*dflt, cf, ms) : Value();
        }
        std::string buf;
        exec(node->body, cf, &buf, ms);
        return Value::safe(std::move(buf));
    });
}

void exec(const NodeList& nodes, const FrameP& frame, std::string* out, RenderState& st) {
    for (const auto& np : nodes) {
        const Node& n = *np;
        try {
            switch (n.kind) {
                case Node::Text:
                    if (out) *out += n.text;
                    break;
                case Node::Output:
                    if (out) *out += escape_value(eval(*n.expr, frame, st));
                    break;
                case Node::If:
                    for (auto& [cond, body] : n.branches) {
                        if (!cond || eval(*cond, frame, st).truthy()) {
                            exec(body, frame, out, st);
                            break;
                        }
                    }
                    break;
                case Node::For: {
                    Value::List items = py_iterate(eval(*n.expr, frame, st));
                    auto lf = std::make_shared<Frame>();
                    lf->parent = frame;
                    if (n.filter) {
                        Value::List kept;
                        for (auto& it : items) {
                            assign(lf, n.targets, it);
                            if (eval(*n.filter, lf, st).truthy()) kept.push_back(it);
                        }
                        items = std::move(kept);
                    }
                    if (items.empty()) {
                        exec(n.else_body, lf, out, st);
                        break;
                    }
                    for (size_t i = 0; i < items.size(); ++i) {
                        assign(lf, n.targets, items[i]);
                        lf->vars["loop"] = Value(std::make_shared<LoopObject>(i, items.size()));
                        exec(n.body, lf, out, st);
                    }
                    break;
                }
                case Node::Set:
                    if (n.expr) assign(frame, n.targets, eval(*n.expr, frame, st));
                    else {
                        std::string buf;
                        exec(n.body, frame, &buf, st);
                        assign(frame, n.targets, Value::safe(buf));
                    }
                    break;
                case Node::With: {
                    auto wf = std::make_shared<Frame>();
                    wf->parent = frame;
                    for (auto& [k, x] : n.assigns) wf->vars[k] = eval(*x, frame, st);
                    exec(n.body, wf, out, st);
                    break;
                }
                case Node::Block: {
                    if (!out) break;
                    auto it = st.blocks.find(n.text);
                    const Node* chosen = &n;
                    TemplateP owner = st.cur;
                    if (it != st.blocks.end() && !it->second.empty()) {
                        chosen = it->second.front().node;
                        owner = it->second.front().tpl;
                    }
                    auto bf = std::make_shared<Frame>();
                    bf->parent = st.ctx;
                    TemplateP saved = st.cur;
                    st.cur = owner;
                    exec(chosen->body, bf, out, st);
                    st.cur = saved;
                    break;
                }
                case Node::Extends:
                    break;
                case Node::Include: {
                    if (!out) break;
                    Value name = eval(*n.expr, frame, st);
                    TemplateP tpl;
                    try {
                        tpl = st.env->get(name.to_string());
                    } catch (const std::exception&) {
                        if (n.ignore_missing) break;
                        throw;
                    }
                    auto ictx = std::make_shared<Frame>();
                    ictx->parent = n.with_context ? frame : st.env->globals();
                    RenderState is{st.env, ictx, {}, tpl};
                    render_chain(tpl, is, *out);
                    break;
                }
                case Node::Import: {
                    TemplateP tpl = st.env->get(eval(*n.expr, frame, st).to_string());
                    FrameP mf = eval_module(tpl, n.with_context ? st.ctx : st.env->globals(), st);
                    frame->vars[n.text] = Value(std::make_shared<ModuleObject>(mf));
                    break;
                }
                case Node::FromImport: {
                    TemplateP tpl = st.env->get(eval(*n.expr, frame, st).to_string());
                    FrameP mf = eval_module(tpl, n.with_context ? st.ctx : st.env->globals(), st);
                    for (auto& [nm, alias] : n.names) {
                        auto it = mf->vars.find(nm);
                        if (it == mf->vars.end()) throw TemplateError("the template '" + tpl->name + "' does not export '" + nm + "'");
                        frame->vars[alias] = it->second;
                    }
                    break;
                }
                case Node::Macro:
                    define_macro(n, frame, st);
                    break;
            }
        } catch (const std::exception& ex) {
            rethrow_at(st.cur ? st.cur->name : "<template>", n.line, ex);
        }
    }
}

void render_chain(const TemplateP& tpl, RenderState& st, std::string& out) {
    TemplateP saved = st.cur;
    st.cur = tpl;
    for (auto& [name, node] : tpl->blocks) st.blocks[name].push_back({node, tpl});
    if (tpl->extends) {
        exec(tpl->body, st.ctx, nullptr, st);
        Value parent = eval(*tpl->extends, st.ctx, st);
        TemplateP ptpl = st.env->get(parent.to_string());
        render_chain(ptpl, st, out);
    } else {
        exec(tpl->body, st.ctx, &out, st);
    }
    st.cur = saved;
}

}  // namespace

// ═════════════════════════════════════════════════════════════════════════════
// Public API
// ═════════════════════════════════════════════════════════════════════════════
const Value* Frame::lookup(const std::string& name) const {
    for (const Frame* f = this; f; f = f->parent.get()) {
        auto it = f->vars.find(name);
        if (it != f->vars.end()) return &it->second;
    }
    return nullptr;
}

std::string escape_value(const Value& v) {
    if (v.is_markup()) return v.str();
    if (v.is_undefined()) return "";
    return core::html_escape(v.to_string());
}

TemplateP parse_template(const std::string& source, const std::string& name) {
    Lexer lx(source, name);
    Parser p(lx.run(), name);
    return p.parse();
}

Environment::Environment(std::string template_dir, bool auto_reload)
    : dir_(std::move(template_dir)), auto_reload_(auto_reload), globals_(std::make_shared<Frame>()) {
    register_builtin_filters(*this);
}

TemplateP Environment::load(const std::string& name) {
    if (name.find("..") != std::string::npos) throw TemplateError("invalid template name " + name);
    std::string path = dir_ + "/" + name;
    std::ifstream f(path, std::ios::binary);
    if (!f) throw TemplateError("template not found: " + name);
    std::stringstream ss;
    ss << f.rdbuf();
    return parse_template(ss.str(), name);
}

TemplateP Environment::get(const std::string& name) {
    long long mtime = 0;
    if (auto_reload_) {
        struct stat sb{};
        if (stat((dir_ + "/" + name).c_str(), &sb) == 0) mtime = static_cast<long long>(sb.st_mtim.tv_sec) * 1000000000LL + sb.st_mtim.tv_nsec;
    }
    {
        std::lock_guard lk(mu_);
        auto it = cache_.find(name);
        if (it != cache_.end() && (!auto_reload_ || it->second.mtime == mtime)) return it->second.tpl;
    }
    TemplateP t = load(name);
    std::lock_guard lk(mu_);
    cache_[name] = {t, mtime};
    return t;
}

TemplateP Environment::from_string(const std::string& source, const std::string& name) {
    TemplateP t = parse_template(source, name);
    std::lock_guard lk(mu_);
    cache_[name] = {t, 0};
    return t;
}

std::string Environment::render_template(const TemplateP& tpl, const Value::DictP& vars) {
    auto ctx = std::make_shared<Frame>();
    ctx->parent = globals_;
    if (vars)
        for (auto& [k, v] : vars->entries) ctx->vars[k.to_string()] = v;
    RenderState st{this, ctx, {}, tpl};
    std::string out;
    render_chain(tpl, st, out);
    return out;
}

std::string Environment::render(const std::string& name, const Value::DictP& vars) { return render_template(get(name), vars); }

const FilterFn* Environment::filter(const std::string& name) const {
    auto it = filters_.find(name);
    return it == filters_.end() ? nullptr : &it->second;
}

const TestFn* Environment::test(const std::string& name) const {
    auto it = tests_.find(name);
    return it == tests_.end() ? nullptr : &it->second;
}

Value Environment::apply_filter(const std::string& name, const Value& input, const CallArgs& args) {
    const FilterFn* f = filter(name);
    if (!f) throw TemplateError("no filter named '" + name + "'");
    return (*f)(*this, input, args);
}

}  // namespace view
