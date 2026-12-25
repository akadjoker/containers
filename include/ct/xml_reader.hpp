#pragma once

// XmlReader: leitor XML 1.0 + Namespaces em modo "pull" (next() devolve um evento de cada vez), para quem constroi a sua
// propria arvore (um DOM) em vez da do ct::Xml. Da tudo o que o documento tem: elementos com os atributos e os
// namespaces resolvidos, texto (entidades expandidas, fins de linha normalizados), CDATA, comentarios, PIs, doctype com
// os ids e as entidades internas, a declaracao XML. Os erros sao codigos com a posicao (offset no texto dado) e os
// argumentos que uma mensagem precisa; quem le escolhe as frases. Um erro fatal para a leitura (Event::Error); os de
// namespace nao param, ficam em problems() e o elemento sai com o nome tal como esta escrito, sem namespace.
// Modo fragmento: o conteudo de um elemento (texto no topo, varios elementos, sem doctype), com os namespaces que o
// contexto ja tem (bind()).

#include "detail/utils.hpp"
#include "span.hpp"
#include "string.hpp"
#include "vector.hpp"

namespace ct
{
    class XmlReader
    {
    public:
        enum class Event : unsigned char
        {
            XmlDecl,
            Doctype,
            StartElement,
            EndElement,
            Text,
            CData,
            Comment,
            PI,
            End,
            Error
        };

        enum class Err : unsigned char
        {
            None,
            DocumentEmpty,
            StartTagExpected,
            ExtraContent,
            TagMismatch,          // a: o elemento aberto, line: a linha dele, b: o nome do fecho
            PrematureEnd,         // a: o elemento aberto, line: a linha dele
            AttrRedefined,        // a: o atributo
            AttValueQuote,
            AttValueLt,
            AttValueUnterminated,
            AttrConstruct,
            AttrNoValue,          // a: o atributo
            StartTagUnterminated, // a: o elemento, line: a linha dele
            EntityUndefined,      // a: a entidade
            EntityNoName,
            EntitySemicolon,
            EntityLoop,
            CharRefInvalid,       // number: o valor
            CharRefDigits,        // number: 1 hexadecimal, 0 decimal
            InvalidChar,          // number: o caracter
            CdataEndInContent,
            CdataUnterminated,    // a: o principio do conteudo
            CommentDoubleHyphen,  // a: o comentario ate ao "--"
            CommentUnterminated,  // a: o principio do conteudo
            PiNoTarget,
            PiReserved,
            PiUnterminated,       // a: o alvo
            PiSpace,              // a: o alvo
            DoctypeNoName,
            DoctypeLiteral,
            DoctypeUnterminated,
            InternalSubset,
            DeclUnterminated,
            InvalidElementName,
            EndTagGt,
            NsPrefixUndefined,     // nao fatal. a: o prefixo, b: o nome local, c: o elemento (atributos)
            NsAttrPrefixUndefined, // nao fatal. a: o prefixo, b: o nome local, c: o elemento
            NsEmpty                // nao fatal. a: o prefixo
        };

        struct Problem
        {
            Err code;
            std::size_t offset;
            std::size_t line;
            std::uint32_t number;
            String a, b, c;
            Problem() : code(Err::None), offset(0), line(0), number(0) {}
        };

        struct Attribute
        {
            String name; // qualificado, como escrito
            String value;
            String uri;  // vazio = sem namespace
            std::size_t prefix_len;
            Attribute() : prefix_len(0) {}
            StringView prefix() const { return StringView(name.data(), prefix_len); }
            StringView local() const { return prefix_len ? StringView(name.data() + prefix_len + 1, name.size() - prefix_len - 1) : StringView(name.data(), name.size()); }
        };

        static const char *xml_ns() { return "http://www.w3.org/XML/1998/namespace"; }
        static const char *xmlns_ns() { return "http://www.w3.org/2000/xmlns/"; }

        XmlReader(const char *text, std::size_t len, bool fragment = false)
            : s_(text), n_(len), i_(0), fragment_(fragment), state_(fragment ? kContent : kStart), pending_end_(false),
              self_closing_(false), root_seen_(false), attr_count_(0), prefix_len_(0), standalone_(-1), line_off_(0), line_no_(1)
        {
        }

        // Um namespace que o contexto ja tem (fragmento): prefix "" e o por omissao.
        void bind(StringView prefix, StringView uri)
        {
            Binding b;
            b.prefix.append(prefix.data(), prefix.size());
            b.uri.append(uri.data(), uri.size());
            b.depth = 0;
            bindings_.push_back(detail::move(b));
        }

        // As entidades que o documento nao declara (as do HTML num XHTML): find(name, out, user) acrescenta a out o texto que
        // a entidade vale, tal e qual, e diz se a conhece.
        void set_entities(bool (*find)(StringView name, String &out, void *user), void *user)
        {
            find_entity_ = find;
            find_user_ = user;
        }

        Event next();

        // StartElement / EndElement: o nome qualificado, o prefixo, o local, o namespace (vazio = nenhum).
        // PI: name() e o alvo. Doctype: name() e o nome.
        StringView name() const { return StringView(name_.data(), name_.size()); }
        StringView prefix() const { return StringView(name_.data(), prefix_len_); }
        StringView local() const { return prefix_len_ ? StringView(name_.data() + prefix_len_ + 1, name_.size() - prefix_len_ - 1) : name(); }
        const String &uri() const { return uri_; }
        bool self_closing() const { return self_closing_; }
        std::size_t attribute_count() const { return attr_count_; }
        const Attribute &attribute(std::size_t k) const { return attrs_[k]; }
        // Text / CData / Comment / PI: os dados.
        const String &data() const { return data_; }
        // Doctype
        const String &public_id() const { return public_id_; }
        const String &system_id() const { return system_id_; }
        // XmlDecl (vazio quando nao vem); standalone: -1 nao diz, 0 no, 1 yes
        const String &version() const { return version_; }
        const String &encoding() const { return encoding_; }
        int standalone() const { return standalone_; }
        // A profundidade depois do evento (os elementos abertos).
        std::size_t depth() const { return open_.size(); }
        // O primeiro erro fatal (depois de Event::Error) e os nao fatais, por ordem.
        const Problem &error() const { return error_; }
        const Vector<Problem> &problems() const { return problems_; }
        bool root_seen() const { return root_seen_; }

        // Linha e coluna (contadas de 1, colunas em bytes) de um offset.
        void line_col(std::size_t offset, std::size_t &line, std::size_t &col)
        {
            if (offset > n_)
                offset = n_;
            if (offset < line_off_)
            {
                line_off_ = 0;
                line_no_ = 1;
                line_start_ = 0;
            }
            for (std::size_t k = line_off_; k < offset; ++k)
                if (s_[k] == '\n' || (s_[k] == '\r' && !(k + 1 < n_ && s_[k + 1] == '\n')))
                    ++line_no_, line_start_ = k + 1;
            line_off_ = offset;
            line = line_no_;
            col = offset - line_start_ + 1;
        }

    private:
        enum State : unsigned char
        {
            kStart,
            kProlog,
            kContent,
            kEpilog,
            kDone
        };
        struct Binding
        {
            String prefix, uri;
            std::size_t depth;
        };
        struct Open
        {
            String name;
            std::size_t line;
        };
        struct Entity
        {
            String name, value;
        };

        const char *s_;
        std::size_t n_, i_;
        bool fragment_;
        State state_;
        bool pending_end_, self_closing_, root_seen_, doctype_seen_ = false, failed_ = false;
        std::size_t attr_count_, prefix_len_;
        int standalone_;
        std::size_t line_off_, line_no_, line_start_ = 0;
        String name_, uri_, data_, public_id_, system_id_, version_, encoding_;
        Vector<Attribute> attrs_;
        Vector<Binding> bindings_;
        Vector<Open> open_;
        Vector<Entity> entities_;
        Problem error_;
        Vector<Problem> problems_;
        std::size_t expanded_ = 0;
        bool (*find_entity_)(StringView, String &, void *) = nullptr;
        void *find_user_ = nullptr;

        static bool is_ws(char c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r'; }
        static bool name_start(char c)
        {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == ':' || static_cast<unsigned char>(c) >= 0x80;
        }
        static bool name_char(char c) { return name_start(c) || (c >= '0' && c <= '9') || c == '-' || c == '.'; }
        bool at(const char *lit) const
        {
            std::size_t k = 0;
            for (; lit[k]; ++k)
                if (i_ + k >= n_ || s_[i_ + k] != lit[k])
                    return false;
            return true;
        }
        std::size_t find(const char *lit, std::size_t from) const
        {
            const std::size_t m = std::strlen(lit);
            for (std::size_t k = from; k + m <= n_; ++k)
                if (s_[k] == lit[0] && std::memcmp(s_ + k, lit, m) == 0)
                    return k;
            return n_;
        }
        std::size_t line_of(std::size_t offset)
        {
            std::size_t line, col;
            line_col(offset, line, col);
            return line;
        }
        bool skip_ws()
        {
            const std::size_t a = i_;
            while (i_ < n_ && is_ws(s_[i_]))
                ++i_;
            return i_ > a;
        }
        bool read_name(String &out)
        {
            out.clear();
            if (i_ >= n_ || !name_start(s_[i_]))
                return false;
            const std::size_t a = i_;
            while (i_ < n_ && name_char(s_[i_]))
                ++i_;
            out.append(s_ + a, i_ - a);
            return true;
        }
        Problem &problem(Err code, std::size_t offset)
        {
            Problem p;
            p.code = code;
            p.offset = offset;
            problems_.push_back(detail::move(p));
            return problems_.back();
        }
        void fail(Err code, std::size_t offset) { fail_with(code, offset, StringView(), StringView(), 0, 0); }
        void fail_with(Err code, std::size_t offset, StringView a, StringView b, std::size_t line, std::uint32_t number)
        {
            error_ = Problem();
            error_.code = code;
            error_.offset = offset;
            error_.line = line;
            error_.number = number;
            error_.a.append(a.data(), a.size());
            error_.b.append(b.data(), b.size());
            failed_ = true;
        }
        static void put_utf8(String &out, std::uint32_t cp)
        {
            if (cp < 0x80)
                out.push_back(static_cast<char>(cp));
            else if (cp < 0x800)
            {
                out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            else if (cp < 0x10000)
            {
                out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            else
            {
                out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
        }
        static bool xml_char(std::uint32_t v)
        {
            return v == 9 || v == 10 || v == 13 || (v >= 0x20 && v <= 0xD7FF) || (v >= 0xE000 && v <= 0xFFFD) || (v >= 0x10000 && v <= 0x10FFFF);
        }
        const Entity *entity(StringView name) const
        {
            for (std::size_t k = 0; k < entities_.size(); ++k)
                if (entities_[k].name.size() == name.size() && std::memcmp(entities_[k].name.data(), name.data(), name.size()) == 0)
                    return &entities_[k];
            return nullptr;
        }
        // O valor de uma entidade interna: as referencias a outras entidades sao expandidas aqui (com limite contra ciclos e
        // amplificacao).
        void expand(const String &value, String &out, int depth, std::size_t offset)
        {
            if (depth > 40)
                return fail(Err::EntityLoop, offset);
            for (std::size_t k = 0; k < value.size(); ++k)
            {
                if (value[k] != '&')
                {
                    out.push_back(value[k]);
                    continue;
                }
                std::size_t e = k + 1;
                while (e < value.size() && value[e] != ';')
                    ++e;
                const StringView nm(value.data() + k + 1, e - k - 1);
                const char *pre = predefined(nm);
                if (pre)
                    out.push_back(*pre);
                else if (const Entity *en = entity(nm))
                {
                    expand(en->value, out, depth + 1, offset);
                    if (failed_)
                        return;
                }
                else if (!find_entity_ || !find_entity_(nm, out, find_user_))
                    return fail_with(Err::EntityUndefined, offset, nm, StringView(), 0, 0);
                k = e;
            }
            expanded_ += value.size();
            if (expanded_ > (std::size_t(1) << 24))
                return fail(Err::EntityLoop, offset);
        }
        static const char *predefined(StringView n)
        {
            if (n.size() == 2 && n[0] == 'l' && n[1] == 't')
                return "<";
            if (n.size() == 2 && n[0] == 'g' && n[1] == 't')
                return ">";
            if (n.size() == 3 && std::memcmp(n.data(), "amp", 3) == 0)
                return "&";
            if (n.size() == 4 && std::memcmp(n.data(), "apos", 4) == 0)
                return "'";
            if (n.size() == 4 && std::memcmp(n.data(), "quot", 4) == 0)
                return "\"";
            return nullptr;
        }
        // Em '&': acrescenta a out o que a referencia vale.
        void reference(String &out)
        {
            if (i_ + 1 < n_ && s_[i_ + 1] == '#')
            {
                std::size_t j = i_ + 2;
                const bool hex = j < n_ && s_[j] == 'x';
                if (hex)
                    ++j;
                const std::size_t st = j;
                std::uint32_t v = 0;
                bool big = false;
                for (; j < n_; ++j)
                {
                    const char c = s_[j];
                    unsigned d;
                    if (c >= '0' && c <= '9')
                        d = static_cast<unsigned>(c - '0');
                    else if (hex && c >= 'a' && c <= 'f')
                        d = static_cast<unsigned>(c - 'a' + 10);
                    else if (hex && c >= 'A' && c <= 'F')
                        d = static_cast<unsigned>(c - 'A' + 10);
                    else
                        break;
                    v = v * (hex ? 16 : 10) + d;
                    if (v > 0x10FFFF)
                        big = true, v = 0x110000;
                }
                if (j == st || j >= n_ || s_[j] != ';')
                {
                    i_ = j;
                    return fail_with(Err::CharRefDigits, i_, StringView(), StringView(), 0, hex ? 1 : 0);
                }
                i_ = j + 1;
                if (big || !xml_char(v))
                    return fail_with(Err::CharRefInvalid, i_, StringView(), StringView(), 0, v);
                put_utf8(out, v);
                return;
            }
            ++i_;
            const std::size_t a = i_;
            if (i_ >= n_ || !name_start(s_[i_]))
                return fail(Err::EntityNoName, i_);
            while (i_ < n_ && name_char(s_[i_]))
                ++i_;
            const StringView nm(s_ + a, i_ - a);
            if (i_ >= n_ || s_[i_] != ';')
                return fail(Err::EntitySemicolon, i_);
            ++i_;
            if (const char *pre = predefined(nm))
            {
                out.push_back(*pre);
                return;
            }
            if (const Entity *en = entity(nm))
            {
                expand(en->value, out, 1, i_);
                if (failed_)
                    return;
                return;
            }
            if (find_entity_ && find_entity_(nm, out, find_user_))
                return;
            return fail_with(Err::EntityUndefined, i_, nm, StringView(), 0, 0);
        }
        // Um caracter que o XML nao deixa (os de controlo; o resto do UTF-8 passa como esta).
        void check_char(std::size_t k)
        {
            const unsigned char c = static_cast<unsigned char>(s_[k]);
            if (c < 0x20 && c != 9 && c != 10 && c != 13)
                return fail_with(Err::InvalidChar, k, StringView(), StringView(), 0, c);
        }
        void attr_value(String &out)
        {
            out.clear();
            if (i_ >= n_ || (s_[i_] != '"' && s_[i_] != '\''))
                return fail(Err::AttValueQuote, i_);
            const char q = s_[i_++];
            for (;;)
            {
                if (i_ >= n_)
                    return fail(Err::AttValueUnterminated, i_);
                const char c = s_[i_];
                if (c == q)
                {
                    ++i_;
                    return;
                }
                if (c == '<')
                    return fail(Err::AttValueLt, i_);
                if (c == '&')
                {
                    reference(out);
                    if (failed_)
                        return;
                    continue;
                }
                check_char(i_);
                if (failed_)
                    return;
                if (c == '\r' && i_ + 1 < n_ && s_[i_ + 1] == '\n')
                    ++i_;
                out.push_back(is_ws(c) ? ' ' : c);
                ++i_;
            }
        }
        const String *lookup(StringView prefix) const
        {
            if (prefix.size() == 3 && std::memcmp(prefix.data(), "xml", 3) == 0)
                return nullptr;
            for (std::size_t k = bindings_.size(); k-- > 0;)
                if (bindings_[k].prefix.size() == prefix.size() && std::memcmp(bindings_[k].prefix.data(), prefix.data(), prefix.size()) == 0)
                    return &bindings_[k].uri;
            return nullptr;
        }
        Event start_tag()
        {
            const std::size_t at_start = i_;
            ++i_;
            read_name(name_);
            attr_count_ = 0;
            for (;;)
            {
                const bool sp = skip_ws();
                if (i_ < n_ && (s_[i_] == '>' || (s_[i_] == '/' && i_ + 1 < n_ && s_[i_ + 1] == '>')))
                    break;
                if (i_ >= n_)
                    return fail_with(Err::StartTagUnterminated, i_, name_, StringView(), line_of(at_start), 0), Event::Error;
                if (!sp || !name_start(s_[i_]))
                    return fail(Err::AttrConstruct, i_), Event::Error;
                if (attr_count_ == attrs_.size())
                    attrs_.push_back(Attribute());
                Attribute &a = attrs_[attr_count_];
                read_name(a.name);
                skip_ws();
                if (i_ >= n_ || s_[i_] != '=')
                    return fail_with(Err::AttrNoValue, i_, a.name, StringView(), 0, 0), Event::Error;
                ++i_;
                skip_ws();
                attr_value(a.value);
                if (failed_)
                    return Event::Error;
                for (std::size_t k = 0; k < attr_count_; ++k)
                    if (attrs_[k].name == a.name)
                        return fail_with(Err::AttrRedefined, i_, a.name, StringView(), 0, 0), Event::Error;
                ++attr_count_;
            }
            self_closing_ = s_[i_] == '/';
            const std::size_t end_of_attrs = i_;
            i_ += self_closing_ ? 2 : 1;
            if (!fragment_ && open_.empty())
            {
                if (root_seen_)
                    return fail(Err::ExtraContent, at_start), Event::Error;
                root_seen_ = true;
            }
            const std::size_t depth = open_.size() + 1;
            // os xmlns primeiro (valem para o proprio elemento)
            for (std::size_t k = 0; k < attr_count_; ++k)
            {
                Attribute &a = attrs_[k];
                const bool def = a.name == "xmlns";
                const bool pre = !def && a.name.size() > 6 && std::memcmp(a.name.data(), "xmlns:", 6) == 0;
                a.prefix_len = 0;
                a.uri.clear();
                if (!def && !pre)
                    continue;
                if (pre)
                    a.prefix_len = 5;
                a.uri.append(xmlns_ns());
                if (pre && a.value.empty())
                {
                    Problem &p = problem(Err::NsEmpty, end_of_attrs);
                    p.a.append(a.name.data() + 6, a.name.size() - 6);
                    continue;
                }
                Binding b;
                if (pre)
                    b.prefix.append(a.name.data() + 6, a.name.size() - 6);
                b.uri = a.value;
                b.depth = depth;
                bindings_.push_back(detail::move(b));
            }
            // o elemento
            std::size_t colon = 0;
            while (colon < name_.size() && name_[colon] != ':')
                ++colon;
            uri_.clear();
            prefix_len_ = 0;
            if (colon < name_.size() && colon > 0)
            {
                const StringView px(name_.data(), colon);
                if (px.size() == 3 && std::memcmp(px.data(), "xml", 3) == 0)
                    uri_.append(xml_ns()), prefix_len_ = colon;
                else if (const String *u = lookup(px))
                {
                    if (!u->empty())
                        uri_ = *u, prefix_len_ = colon;
                }
                if (prefix_len_ == 0)
                {
                    Problem &p = problem(Err::NsPrefixUndefined, end_of_attrs);
                    p.a.append(px.data(), px.size());
                    p.b.append(name_.data() + colon + 1, name_.size() - colon - 1);
                }
            }
            else if (const String *u = lookup(StringView("", 0)))
                uri_ = *u;
            // os outros atributos (sem prefixo: sem namespace)
            for (std::size_t k = 0; k < attr_count_; ++k)
            {
                Attribute &a = attrs_[k];
                if (!a.uri.empty())
                    continue;
                std::size_t c = 0;
                while (c < a.name.size() && a.name[c] != ':')
                    ++c;
                if (c == a.name.size() || c == 0)
                    continue;
                const StringView px(a.name.data(), c);
                if (px.size() == 3 && std::memcmp(px.data(), "xml", 3) == 0)
                    a.uri.append(xml_ns()), a.prefix_len = c;
                else if (const String *u = lookup(px))
                    a.uri = *u, a.prefix_len = c;
                else
                {
                    Problem &p = problem(Err::NsAttrPrefixUndefined, end_of_attrs);
                    p.a.append(px.data(), px.size());
                    p.b.append(a.name.data() + c + 1, a.name.size() - c - 1);
                    p.c = name_;
                }
            }
            Open o;
            o.name = name_;
            o.line = line_of(at_start);
            open_.push_back(detail::move(o));
            if (self_closing_)
                pending_end_ = true;
            return Event::StartElement;
        }
        void pop_element()
        {
            const std::size_t depth = open_.size();
            while (!bindings_.empty() && bindings_.back().depth >= depth && bindings_.back().depth != 0)
                bindings_.pop_back();
            open_.pop_back();
            if (!fragment_ && open_.empty())
                state_ = kEpilog;
        }
        Event comment()
        {
            const std::size_t at_start = i_;
            i_ += 4;
            const std::size_t e = find("--", i_);
            if (e >= n_)
            {
                const std::size_t m = n_ - i_ < 50 ? n_ - i_ : 50;
                return fail_with(Err::CommentUnterminated, at_start, StringView(s_ + i_, m), StringView(), 0, 0), Event::Error;
            }
            if (e + 2 >= n_ || s_[e + 2] != '>')
                return fail_with(Err::CommentDoubleHyphen, e, StringView(s_ + i_, e - i_), StringView(), 0, 0), Event::Error;
            data_.clear();
            text_range(i_, e);
            i_ = e + 3;
            return Event::Comment;
        }
        // data_ += s_[a, b) com os fins de linha normalizados
        void text_range(std::size_t a, std::size_t b)
        {
            for (std::size_t k = a; k < b; ++k)
            {
                const char c = s_[k];
                if (c == '\r')
                {
                    data_.push_back('\n');
                    if (k + 1 < b && s_[k + 1] == '\n')
                        ++k;
                }
                else
                    data_.push_back(c);
            }
        }
        Event pi()
        {
            const std::size_t at_start = i_;
            i_ += 2;
            if (!read_name(name_))
                return fail(Err::PiNoTarget, i_), Event::Error;
            if (name_.size() == 3 && (name_[0] | 0x20) == 'x' && (name_[1] | 0x20) == 'm' && (name_[2] | 0x20) == 'l')
                return fail(Err::PiReserved, i_), Event::Error;
            const std::size_t e = find("?>", i_);
            if (e >= n_)
                return fail_with(Err::PiUnterminated, at_start, name_, StringView(), 0, 0), Event::Error;
            if (e > i_ && !is_ws(s_[i_]))
                return fail_with(Err::PiSpace, i_, name_, StringView(), 0, 0), Event::Error;
            while (i_ < e && is_ws(s_[i_]))
                ++i_;
            data_.clear();
            text_range(i_, e);
            i_ = e + 2;
            return Event::PI;
        }
        void literal(String &out)
        {
            out.clear();
            if (i_ >= n_ || (s_[i_] != '"' && s_[i_] != '\''))
                return fail(Err::DoctypeLiteral, i_);
            const char q = s_[i_];
            std::size_t e = i_ + 1;
            while (e < n_ && s_[e] != q)
                ++e;
            if (e >= n_)
                return fail(Err::DoctypeLiteral, i_);
            out.append(s_ + i_ + 1, e - i_ - 1);
            i_ = e + 1;
        }
        Event doctype()
        {
            i_ += 9;
            skip_ws();
            if (!read_name(name_))
                return fail(Err::DoctypeNoName, i_), Event::Error;
            skip_ws();
            public_id_.clear();
            system_id_.clear();
            if (at("PUBLIC"))
            {
                i_ += 6;
                skip_ws();
                literal(public_id_);
                if (failed_)
                    return Event::Error;
                skip_ws();
                if (i_ < n_ && (s_[i_] == '"' || s_[i_] == '\''))
                {
                    literal(system_id_);
                    if (failed_)
                        return Event::Error;
                }
                skip_ws();
            }
            else if (at("SYSTEM"))
            {
                i_ += 6;
                skip_ws();
                literal(system_id_);
                if (failed_)
                    return Event::Error;
                skip_ws();
            }
            if (i_ < n_ && s_[i_] == '[')
            {
                ++i_;
                internal_subset();
                if (failed_)
                    return Event::Error;
                skip_ws();
            }
            if (i_ >= n_ || s_[i_] != '>')
                return fail(Err::DoctypeUnterminated, i_), Event::Error;
            ++i_;
            return Event::Doctype;
        }
        void internal_subset()
        {
            String nm, val;
            for (;;)
            {
                skip_ws();
                if (i_ >= n_)
                    return fail(Err::InternalSubset, i_);
                if (s_[i_] == ']')
                {
                    ++i_;
                    return;
                }
                if (at("<!--"))
                {
                    const std::size_t e = find("-->", i_ + 4);
                    if (e >= n_)
                        return fail(Err::InternalSubset, i_);
                    i_ = e + 3;
                    continue;
                }
                if (at("<?"))
                {
                    const std::size_t e = find("?>", i_ + 2);
                    if (e >= n_)
                        return fail(Err::InternalSubset, i_);
                    i_ = e + 2;
                    continue;
                }
                if (s_[i_] == '%')
                {
                    while (i_ < n_ && s_[i_] != ';')
                        ++i_;
                    ++i_;
                    continue;
                }
                if (!at("<!"))
                    return fail(Err::InternalSubset, i_);
                if (at("<!ENTITY"))
                {
                    i_ += 8;
                    skip_ws();
                    const bool pe = i_ < n_ && s_[i_] == '%';
                    if (pe)
                    {
                        ++i_;
                        skip_ws();
                    }
                    read_name(nm);
                    skip_ws();
                    if (i_ < n_ && (s_[i_] == '"' || s_[i_] == '\''))
                    {
                        const char q = s_[i_];
                        std::size_t e = i_ + 1;
                        while (e < n_ && s_[e] != q)
                            ++e;
                        if (e >= n_)
                            return fail(Err::InternalSubset, i_);
                        // as referencias de caracter valem ja; as de entidade quando a entidade e usada
                        val.clear();
                        for (std::size_t k = i_ + 1; k < e; ++k)
                        {
                            if (s_[k] == '&' && k + 1 < e && s_[k + 1] == '#')
                            {
                                const std::size_t save = i_;
                                i_ = k;
                                reference(val);
                                if (failed_)
                                    return;
                                k = i_ - 1;
                                i_ = save;
                            }
                            else
                                val.push_back(s_[k]);
                        }
                        i_ = e + 1;
                        if (!pe && !nm.empty() && !entity(nm))
                        {
                            Entity en;
                            en.name = nm;
                            en.value = val;
                            entities_.push_back(detail::move(en));
                        }
                    }
                }
                // o resto da declaracao (as aspas podem ter '>')
                while (i_ < n_ && s_[i_] != '>')
                {
                    if (s_[i_] == '"' || s_[i_] == '\'')
                    {
                        const char q = s_[i_];
                        ++i_;
                        while (i_ < n_ && s_[i_] != q)
                            ++i_;
                    }
                    ++i_;
                }
                if (i_ >= n_)
                    return fail(Err::InternalSubset, i_);
                ++i_;
            }
        }
        void xml_decl()
        {
            const std::size_t e = find("?>", i_);
            if (e >= n_)
                return fail(Err::DeclUnterminated, n_);
            version_.clear();
            encoding_.clear();
            standalone_ = -1;
            String key, val;
            i_ += 5;
            while (i_ < e)
            {
                skip_ws();
                if (i_ >= e || !read_name(key))
                    break;
                skip_ws();
                if (i_ >= e || s_[i_] != '=')
                    break;
                ++i_;
                skip_ws();
                if (i_ >= e || (s_[i_] != '"' && s_[i_] != '\''))
                    break;
                const char q = s_[i_];
                std::size_t v = i_ + 1;
                while (v < e && s_[v] != q)
                    ++v;
                val.clear();
                val.append(s_ + i_ + 1, v - i_ - 1);
                i_ = v + 1;
                if (key == "version")
                    version_ = val;
                else if (key == "encoding")
                    encoding_ = val;
                else if (key == "standalone")
                    standalone_ = val == "yes" ? 1 : 0;
            }
            i_ = e + 2;
        }
        Event text()
        {
            data_.clear();
            for (;;)
            {
                if (i_ >= n_)
                    return Event::Text;
                const char c = s_[i_];
                if (c == '<')
                    return Event::Text;
                if (c == '&')
                {
                    reference(data_);
                    if (failed_)
                        return Event::Error;
                    continue;
                }
                if (c == ']' && at("]]>"))
                    return fail(Err::CdataEndInContent, i_), Event::Error;
                check_char(i_);
                if (failed_)
                    return Event::Error;
                if (c == '\r')
                {
                    data_.push_back('\n');
                    if (i_ + 1 < n_ && s_[i_ + 1] == '\n')
                        ++i_;
                }
                else
                    data_.push_back(c);
                ++i_;
            }
        }
        Event step();
    };

    inline XmlReader::Event XmlReader::next()
    {
        if (state_ == kDone)
            return error_.code == Err::None ? Event::End : Event::Error;
        const Event e = step();
        if (failed_)
        {
            state_ = kDone;
            return Event::Error;
        }
        return e;
    }

    inline XmlReader::Event XmlReader::step()
    {
        if (pending_end_)
        {
            pending_end_ = false;
            name_ = open_.back().name;
            pop_element();
            return Event::EndElement;
        }
        if (state_ == kStart)
        {
            state_ = kProlog;
            if (n_ >= 3 && static_cast<unsigned char>(s_[0]) == 0xEF && static_cast<unsigned char>(s_[1]) == 0xBB && static_cast<unsigned char>(s_[2]) == 0xBF)
                i_ = 3;
            if (at("<?xml") && i_ + 5 < n_ && is_ws(s_[i_ + 5]))
            {
                xml_decl();
                if (failed_)
                    return Event::Error;
                return Event::XmlDecl;
            }
        }
        if (state_ == kProlog || state_ == kEpilog)
        {
            skip_ws();
            if (at("<!--"))
                return comment();
            if (at("<?"))
                return pi();
            if (state_ == kEpilog)
            {
                if (i_ >= n_)
                {
                    state_ = kDone;
                    return Event::End;
                }
                return fail(Err::ExtraContent, i_), Event::Error;
            }
            if (!doctype_seen_ && at("<!DOCTYPE"))
            {
                doctype_seen_ = true;
                return doctype();
            }
            if (i_ >= n_)
                return fail(Err::DocumentEmpty, i_), Event::Error;
            if (s_[i_] != '<')
                return fail(Err::StartTagExpected, i_), Event::Error;
            if (i_ + 1 >= n_ || !name_start(s_[i_ + 1]))
                return fail(Err::InvalidElementName, i_ + 1), Event::Error;
            state_ = kContent;
            return start_tag();
        }
        // kContent
        if (i_ >= n_)
        {
            if (!open_.empty())
                return fail_with(Err::PrematureEnd, i_, open_.back().name, StringView(), open_.back().line, 0), Event::Error;
            state_ = kDone;
            return Event::End;
        }
        if (s_[i_] != '<')
            return text();
        if (i_ + 1 < n_ && s_[i_ + 1] == '/')
        {
            i_ += 2;
            read_name(name_);
            skip_ws();
            if (i_ >= n_ || s_[i_] != '>')
                return fail(Err::EndTagGt, i_), Event::Error;
            ++i_;
            if (open_.empty() || !(open_.back().name == name_))
            {
                if (open_.empty())
                    return fail_with(Err::TagMismatch, i_, StringView(), name_, 0, 0), Event::Error;
                return fail_with(Err::TagMismatch, i_, open_.back().name, name_, open_.back().line, 0), Event::Error;
            }
            pop_element();
            return Event::EndElement;
        }
        if (at("<!--"))
            return comment();
        if (at("<![CDATA["))
        {
            const std::size_t e = find("]]>", i_ + 9);
            if (e >= n_)
            {
                const std::size_t m = n_ - i_ - 9 < 50 ? n_ - i_ - 9 : 50;
                return fail_with(Err::CdataUnterminated, i_, StringView(s_ + i_ + 9, m), StringView(), 0, 0), Event::Error;
            }
            data_.clear();
            text_range(i_ + 9, e);
            i_ = e + 3;
            return Event::CData;
        }
        if (at("<?"))
            return pi();
        if (i_ + 1 >= n_ || !name_start(s_[i_ + 1]))
            return fail(Err::InvalidElementName, i_ + 1), Event::Error;
        return start_tag();
    }
}
