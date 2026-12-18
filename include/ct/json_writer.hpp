#pragma once

#include "json.hpp"

namespace ct
{
    class JsonWriter
    {
    public:
        explicit JsonWriter(String &out, int indent = -1) : out_(out), indent_(indent) {}

        JsonWriter(const JsonWriter &) = delete;
        JsonWriter &operator=(const JsonWriter &) = delete;

        void begin_object()
        {
            prefix();
            out_.push_back('{');
            push(false, false);
        }

        void end_object()
        {
            close(false);
            out_.push_back('}');
        }

        void begin_array(bool one_line = false)
        {
            prefix();
            out_.push_back('[');
            push(true, one_line && indent_ >= 0);
        }

        void end_array()
        {
            close(true);
            out_.push_back(']');
        }

        void key(const char *s, std::size_t n)
        {
            if (levels_.empty() || levels_.back().array || levels_.back().keyed)
                detail::fatal("ct::JsonWriter: chave fora de um objeto ou sem valor na anterior");
            Level &level = levels_.back();
            if (level.count)
                out_.push_back(',');
            detail::json_newline(out_, indent_, static_cast<int>(levels_.size()));
            detail::json_escape_to(out_, s, n);
            out_.push_back(':');
            if (indent_ >= 0)
                out_.push_back(' ');
            level.keyed = true;
        }
        void key(const char *s) { key(s, std::strlen(s)); }
        void key(const String &s) { key(s.data(), s.size()); }

        void null()
        {
            prefix();
            out_.append("null", 4);
        }

        void value(bool b)
        {
            prefix();
            if (b)
                out_.append("true", 4);
            else
                out_.append("false", 5);
        }

        template <typename I, typename detail::enable_if<std::is_integral<I>::value && std::is_signed<I>::value &&
                                                             !detail::is_same<I, bool>::value,
                                                         int>::type = 0>
        void value(I i)
        {
            prefix();
            out_.append_number(static_cast<long long>(i));
        }

        template <typename U, typename detail::enable_if<std::is_integral<U>::value && !std::is_signed<U>::value &&
                                                             !detail::is_same<U, bool>::value,
                                                         int>::type = 0>
        void value(U u)
        {
            prefix();
            out_.append_number(static_cast<unsigned long long>(u));
        }

        void value(double d)
        {
            prefix();
            if (!finite(d))
                out_.append("null", 4);
            else
                detail::json_append_double(out_, d);
        }

        void value(float f)
        {
            prefix();
            if (!finite(static_cast<double>(f)))
                out_.append("null", 4);
            else
                detail::json_append_real(out_, f);
        }

        void value(const char *s, std::size_t n)
        {
            prefix();
            detail::json_escape_to(out_, s, n);
        }
        void value(const char *s) { value(s, std::strlen(s)); }
        void value(const String &s) { value(s.data(), s.size()); }

        void value(const Json &j, bool inline_scalar_arrays = true)
        {
            prefix();
            j.dump_impl(out_, indent_, static_cast<int>(levels_.size()), inline_scalar_arrays);
        }

        bool complete() const { return levels_.empty() && written_; }

    private:
        struct Level
        {
            std::size_t count;
            bool array;
            bool one_line;
            bool keyed;
        };

        static bool finite(double d)
        {
            const double inf = (std::numeric_limits<double>::infinity)();
            return d == d && d != inf && d != -inf;
        }

        void prefix()
        {
            if (levels_.empty())
            {
                if (written_)
                    detail::fatal("ct::JsonWriter: o documento ja tem um valor");
                written_ = true;
                return;
            }
            Level &level = levels_.back();
            if (level.array)
            {
                if (level.count)
                {
                    out_.push_back(',');
                    if (level.one_line)
                        out_.push_back(' ');
                }
                if (!level.one_line)
                    detail::json_newline(out_, indent_, static_cast<int>(levels_.size()));
            }
            else
            {
                if (!level.keyed)
                    detail::fatal("ct::JsonWriter: valor num objeto sem chave");
                level.keyed = false;
            }
            ++level.count;
        }

        void push(bool array, bool one_line)
        {
            Level level;
            level.count = 0;
            level.array = array;
            level.one_line = one_line;
            level.keyed = false;
            levels_.push_back(level);
        }

        void close(bool array)
        {
            if (levels_.empty() || levels_.back().array != array || levels_.back().keyed)
                detail::fatal(array ? "ct::JsonWriter: end_array sem begin_array"
                                    : "ct::JsonWriter: end_object sem begin_object ou com uma chave sem valor");
            const Level level = levels_.back();
            levels_.pop_back();
            if (level.count && !level.one_line)
                detail::json_newline(out_, indent_, static_cast<int>(levels_.size()));
        }

        String &out_;
        Vector<Level> levels_;
        int indent_;
        bool written_ = false;
    };
}
