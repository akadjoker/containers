#pragma once

#include "detail/emoji_tables.hpp"
#include "detail/unicode_tables.hpp"
#include "detail/utils.hpp"
#include "sort.hpp"
#include "span.hpp"
#include "string.hpp"
#include "unicode.hpp"
#include "vector.hpp"

#if defined(__x86_64__) && defined(__GNUC__)
#define CT_JSREGEX_SSSE3 1
#include <tmmintrin.h>
#endif

namespace ct
{
    namespace detail
    {
        namespace jsre
        {
            constexpr std::size_t npos = static_cast<std::size_t>(-1);
            constexpr std::uint32_t kNone = 0xFFFFFFFFu;
            constexpr std::uint32_t kMaxCp = 0x10FFFF;
            constexpr std::int32_t kSat = 1 << 24;
            constexpr int kMaxDepth = 600;

            typedef uni::Tables<> UT;

            enum Flag : unsigned
            {
                F_Global = 1,
                F_IgnoreCase = 2,
                F_Multiline = 4,
                F_DotAll = 8,
                F_Unicode = 16,
                F_UnicodeSets = 32,
                F_Sticky = 64,
                F_HasIndices = 128
            };

            inline int hex_value(unsigned char c) noexcept
            {
                if (c >= '0' && c <= '9')
                    return c - '0';
                if (c >= 'a' && c <= 'f')
                    return c - 'a' + 10;
                if (c >= 'A' && c <= 'F')
                    return c - 'A' + 10;
                return -1;
            }

            inline std::size_t utf8_decode(const char *s, std::size_t n, std::size_t i, std::uint32_t &cp) noexcept
            {
                unsigned char c = static_cast<unsigned char>(s[i]);
                std::size_t len = 1;
                std::uint32_t v = c;
                if (c >= 0xC0 && c < 0xF8)
                {
                    len = c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4);
                    v = c & (0x3Fu >> (len - 1));
                    if (i + len > n)
                        len = 1;
                    else
                        for (std::size_t k = 1; k < len; ++k)
                        {
                            unsigned char d = static_cast<unsigned char>(s[i + k]);
                            if ((d & 0xC0) != 0x80)
                            {
                                len = 1;
                                break;
                            }
                            v = (v << 6) | (d & 0x3F);
                        }
                }
                cp = len == 1 ? c : v;
                return len;
            }

            inline std::size_t utf8_encode(std::uint32_t cp, char out[4]) noexcept
            {
                if (cp < 0x80)
                {
                    out[0] = static_cast<char>(cp);
                    return 1;
                }
                if (cp < 0x800)
                {
                    out[0] = static_cast<char>(0xC0 | (cp >> 6));
                    out[1] = static_cast<char>(0x80 | (cp & 0x3F));
                    return 2;
                }
                if (cp < 0x10000)
                {
                    out[0] = static_cast<char>(0xE0 | (cp >> 12));
                    out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                    out[2] = static_cast<char>(0x80 | (cp & 0x3F));
                    return 2 + 1;
                }
                out[0] = static_cast<char>(0xF0 | (cp >> 18));
                out[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                out[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                out[3] = static_cast<char>(0x80 | (cp & 0x3F));
                return 4;
            }

            struct Range
            {
                std::uint32_t lo;
                std::uint32_t hi;
            };

            class CharSet
            {
            public:
                Vector<Range> r;

                void add(std::uint32_t lo, std::uint32_t hi)
                {
                    if (lo <= hi)
                        r.push_back(Range{lo, hi});
                }

                void add(const CharSet &o)
                {
                    for (std::size_t i = 0; i < o.r.size(); ++i)
                        r.push_back(o.r[i]);
                }

                void norm()
                {
                    if (r.size() < 2)
                        return;
                    ct::sort(r.begin(), r.end(), [](const Range &a, const Range &b) { return a.lo < b.lo; });
                    std::size_t w = 0;
                    for (std::size_t i = 1; i < r.size(); ++i)
                    {
                        if (r[i].lo <= r[w].hi + 1u)
                        {
                            if (r[i].hi > r[w].hi)
                                r[w].hi = r[i].hi;
                        }
                        else
                            r[++w] = r[i];
                    }
                    r.resize(w + 1);
                }

                bool contains(std::uint32_t cp) const noexcept
                {
                    std::size_t lo = 0, hi = r.size();
                    while (lo < hi)
                    {
                        std::size_t mid = (lo + hi) >> 1;
                        if (r[mid].lo <= cp)
                            lo = mid + 1;
                        else
                            hi = mid;
                    }
                    return lo > 0 && cp <= r[lo - 1].hi;
                }

                bool empty() const noexcept { return r.empty(); }

                CharSet complement() const
                {
                    CharSet out;
                    std::uint32_t next = 0;
                    for (std::size_t i = 0; i < r.size(); ++i)
                    {
                        if (r[i].lo > next)
                            out.add(next, r[i].lo - 1);
                        next = r[i].hi + 1;
                    }
                    if (next <= kMaxCp)
                        out.add(next, kMaxCp);
                    return out;
                }

                static CharSet intersect(const CharSet &a, const CharSet &b)
                {
                    CharSet out;
                    std::size_t i = 0, j = 0;
                    while (i < a.r.size() && j < b.r.size())
                    {
                        std::uint32_t lo = a.r[i].lo > b.r[j].lo ? a.r[i].lo : b.r[j].lo;
                        std::uint32_t hi = a.r[i].hi < b.r[j].hi ? a.r[i].hi : b.r[j].hi;
                        if (lo <= hi)
                            out.add(lo, hi);
                        if (a.r[i].hi < b.r[j].hi)
                            ++i;
                        else
                            ++j;
                    }
                    return out;
                }

                static CharSet subtract(const CharSet &a, const CharSet &b)
                {
                    return intersect(a, b.complement());
                }

                static CharSet unite(const CharSet &a, const CharSet &b)
                {
                    CharSet out = a;
                    out.add(b);
                    out.norm();
                    return out;
                }
            };

            struct ClassSet
            {
                std::uint32_t bits[8];
                Vector<Range> ranges;

                ClassSet()
                {
                    for (int i = 0; i < 8; ++i)
                        bits[i] = 0;
                }

                void build(const CharSet &cs)
                {
                    for (std::size_t i = 0; i < cs.r.size(); ++i)
                    {
                        std::uint32_t lo = cs.r[i].lo, hi = cs.r[i].hi;
                        for (std::uint32_t c = lo; c <= hi && c < 256; ++c)
                            bits[c >> 5] |= 1u << (c & 31);
                        if (hi >= 256)
                            ranges.push_back(Range{lo < 256 ? 256 : lo, hi});
                    }
                }

                bool contains(std::uint32_t cp) const noexcept
                {
                    if (cp < 256)
                        return (bits[cp >> 5] >> (cp & 31)) & 1u;
                    std::size_t lo = 0, hi = ranges.size();
                    while (lo < hi)
                    {
                        std::size_t mid = (lo + hi) >> 1;
                        if (ranges[mid].lo <= cp)
                            lo = mid + 1;
                        else
                            hi = mid;
                    }
                    return lo > 0 && cp <= ranges[lo - 1].hi;
                }
            };

            inline std::size_t count_le(const std::uint32_t *a, std::size_t n, std::uint32_t v) noexcept
            {
                std::size_t lo = 0, hi = n;
                while (lo < hi)
                {
                    std::size_t mid = (lo + hi) >> 1;
                    if (a[mid] <= v)
                        lo = mid + 1;
                    else
                        hi = mid;
                }
                return lo;
            }

            inline unsigned general_category(std::uint32_t cp) noexcept
            {
                return UT::kGcVal[count_le(UT::kGcStart, uni::kGcRuns, cp) - 1];
            }

            inline CharSet gc_set(std::uint32_t mask)
            {
                CharSet out;
                for (std::size_t i = 0; i < uni::kGcRuns; ++i)
                {
                    if ((mask >> UT::kGcVal[i]) & 1u)
                        out.add(UT::kGcStart[i], i + 1 < uni::kGcRuns ? UT::kGcStart[i + 1] - 1 : kMaxCp);
                }
                out.norm();
                return out;
            }

            inline CharSet script_set(std::uint32_t id)
            {
                CharSet out;
                for (std::size_t i = 0; i < uni::kScRuns; ++i)
                {
                    if (UT::kScVal[i] == id)
                        out.add(UT::kScStart[i], i + 1 < uni::kScRuns ? UT::kScStart[i + 1] - 1 : kMaxCp);
                }
                out.norm();
                return out;
            }

            inline CharSet script_ext_set(std::uint32_t id)
            {
                CharSet base = script_set(id), listed, hit;
                for (std::size_t i = 0; i < uni::kScxRows; ++i)
                {
                    listed.add(UT::kScxLo[i], UT::kScxHi[i]);
                    for (const std::uint8_t *p = UT::kScxPool + UT::kScxOff[i]; *p != 255; ++p)
                        if (*p == id)
                        {
                            hit.add(UT::kScxLo[i], UT::kScxHi[i]);
                            break;
                        }
                }
                listed.norm();
                hit.norm();
                return CharSet::unite(CharSet::subtract(base, listed), hit);
            }

            inline bool bin_contains(std::size_t idx, std::uint32_t cp) noexcept
            {
                const std::uint32_t *pts = UT::kBinPts + UT::kBinOff[idx];
                std::size_t n = UT::kBinOff[idx + 1] - UT::kBinOff[idx];
                return count_le(pts, n, cp) & 1u;
            }

            inline CharSet bin_set(std::size_t idx)
            {
                CharSet out;
                if (idx == uni::kBinCount)
                    out.add(0, kMaxCp);
                else if (idx == uni::kBinCount + 1)
                    out.add(0, 0x7F);
                else if (idx == uni::kBinCount + 2)
                    out = gc_set(1u << 2).complement();
                else
                {
                    const std::uint32_t *pts = UT::kBinPts + UT::kBinOff[idx];
                    std::size_t n = UT::kBinOff[idx + 1] - UT::kBinOff[idx];
                    for (std::size_t i = 0; i + 1 < n; i += 2)
                        out.add(pts[i], pts[i + 1] - 1);
                }
                out.norm();
                return out;
            }

            inline bool find_name(const uni::NameId *t, std::size_t n, const char *s, std::size_t len, std::uint32_t &id)
            {
                for (std::size_t i = 0; i < n; ++i)
                {
                    if (std::strlen(t[i].name) == len && std::memcmp(t[i].name, s, len) == 0)
                    {
                        id = t[i].id;
                        return true;
                    }
                }
                return false;
            }

            inline std::size_t bin_index(const char *name)
            {
                std::uint32_t id = 0;
                find_name(UT::kBinNames, uni::kBinNameCount, name, std::strlen(name), id);
                return id;
            }

            enum PropResult
            {
                P_Ok,
                P_Invalid,
                P_Strings
            };

            inline PropResult property_set(const char *name, std::size_t nlen, const char *value, std::size_t vlen, bool has_value, CharSet &out, std::uint32_t &smask)
            {
                std::uint32_t id;
                if (has_value)
                {
                    auto is = [&](const char *a) { return std::strlen(a) == nlen && std::memcmp(name, a, nlen) == 0; };
                    if (is("General_Category") || is("gc"))
                    {
                        if (!find_name(UT::kGcNames, uni::kGcNameCount, value, vlen, id))
                            return P_Invalid;
                        out = gc_set(id);
                        return P_Ok;
                    }
                    if (is("Script") || is("sc") || is("Script_Extensions") || is("scx"))
                    {
                        if (!find_name(UT::kScNames, uni::kScNameCount, value, vlen, id))
                            return P_Invalid;
                        out = (is("Script") || is("sc")) ? script_set(id) : script_ext_set(id);
                        return P_Ok;
                    }
                    return P_Invalid;
                }
                if (find_name(UT::kGcNames, uni::kGcNameCount, name, nlen, id))
                {
                    out = gc_set(id);
                    return P_Ok;
                }
                if (find_name(UT::kBinNames, uni::kBinNameCount, name, nlen, id))
                {
                    out = bin_set(id);
                    return P_Ok;
                }
                static const char *const strs[] = {"Basic_Emoji", "Emoji_Keycap_Sequence", "RGI_Emoji_Modifier_Sequence",
                                                   "RGI_Emoji_Flag_Sequence", "RGI_Emoji_Tag_Sequence",
                                                   "RGI_Emoji_ZWJ_Sequence", "RGI_Emoji"};
                static const std::uint32_t smasks[] = {1, 2, 16, 4, 8, 32, 63};
                for (std::size_t i = 0; i < sizeof(strs) / sizeof(strs[0]); ++i)
                    if (std::strlen(strs[i]) == nlen && std::memcmp(strs[i], name, nlen) == 0)
                    {
                        smask = smasks[i];
                        return P_Strings;
                    }
                return P_Invalid;
            }

            inline std::uint32_t canon_upper(std::uint32_t cp) noexcept
            {
                if (cp < 128)
                    return (cp >= 'a' && cp <= 'z') ? cp - 32 : cp;
                std::uint32_t m = unicode::simple_upper(cp);
                if (m == cp || m < 128 || m > 0xFFFF)
                    return cp;
                return m;
            }

            inline std::uint32_t canon_fold(std::uint32_t cp) noexcept
            {
                if (cp < 128)
                    return (cp >= 'A' && cp <= 'Z') ? cp + 32 : cp;
                return unicode::simple_fold(cp);
            }

            inline std::uint32_t canon(std::uint32_t cp, bool unicode) noexcept
            {
                return unicode ? canon_fold(cp) : canon_upper(cp);
            }

            class Equiv
            {
            public:
                explicit Equiv(bool unicode) : unicode_(unicode)
                {
                    const uni::CaseRange *t = unicode ? UT::kFold : UT::kUpper;
                    std::size_t n = unicode ? uni::kFoldRanges : uni::kUpperRanges;
                    for (std::size_t i = 0; i < n; ++i)
                    {
                        for (std::uint32_t cp = t[i].lo; cp <= t[i].hi; cp += t[i].step)
                        {
                            std::uint32_t y = canon(cp, unicode);
                            if (y != cp)
                            {
                                pairs_.push_back((static_cast<std::uint64_t>(y) << 32) | cp);
                                domain_.add(cp, cp);
                            }
                        }
                    }
                    ct::sort(pairs_.begin(), pairs_.end());
                    domain_.norm();
                    for (std::size_t i = 0; i < pairs_.size(); ++i)
                    {
                        const std::uint64_t y = pairs_[i] >> 32;
                        const std::size_t g = i && (pairs_[i - 1] >> 32) == y ? static_cast<std::uint32_t>(groups_.back()) : i;
                        if (g == i)
                            groups_.push_back(y << 32 | g);
                        groups_.push_back(static_cast<std::uint64_t>(static_cast<std::uint32_t>(pairs_[i])) << 32 | g);
                    }
                    ct::sort(groups_.begin(), groups_.end());
                }

                const CharSet &domain() const noexcept { return domain_; }

                void members(std::uint32_t cp, Vector<std::uint32_t> &out) const
                {
                    std::uint32_t y = canon(cp, unicode_);
                    out.push_back(y);
                    std::size_t lo = 0, hi = pairs_.size();
                    while (lo < hi)
                    {
                        std::size_t mid = (lo + hi) >> 1;
                        if ((pairs_[mid] >> 32) < y)
                            lo = mid + 1;
                        else
                            hi = mid;
                    }
                    for (; lo < pairs_.size() && (pairs_[lo] >> 32) == y; ++lo)
                        out.push_back(static_cast<std::uint32_t>(pairs_[lo]));
                }

                /* Only the characters of s that have another case are looked at: [a-z] asks 26 of them, not all there are */
                void closure(CharSet &s) const
                {
                    CharSet add;
                    for (std::size_t k = 0; k < s.r.size(); ++k)
                    {
                        const Range in = s.r[k];
                        std::size_t lo = 0, hi = groups_.size();
                        while (lo < hi)
                        {
                            const std::size_t mid = (lo + hi) >> 1;
                            if (static_cast<std::uint32_t>(groups_[mid] >> 32) < in.lo)
                                lo = mid + 1;
                            else
                                hi = mid;
                        }
                        for (; lo < groups_.size() && static_cast<std::uint32_t>(groups_[lo] >> 32) <= in.hi; ++lo)
                        {
                            std::size_t g = static_cast<std::uint32_t>(groups_[lo]);
                            const std::uint32_t y = static_cast<std::uint32_t>(pairs_[g] >> 32);
                            if (y < in.lo || y > in.hi)
                                add.add(y, y);
                            for (; g < pairs_.size() && static_cast<std::uint32_t>(pairs_[g] >> 32) == y; ++g)
                                if (const std::uint32_t x = static_cast<std::uint32_t>(pairs_[g]); x < in.lo || x > in.hi)
                                    add.add(x, x);
                        }
                    }
                    s.add(add);
                    s.norm();
                }

                CharSet fold(const CharSet &s) const
                {
                    CharSet rem, add;
                    for (std::size_t i = 0; i < pairs_.size(); ++i)
                    {
                        std::uint32_t x = static_cast<std::uint32_t>(pairs_[i]);
                        if (s.contains(x))
                        {
                            rem.add(x, x);
                            add.add(static_cast<std::uint32_t>(pairs_[i] >> 32), static_cast<std::uint32_t>(pairs_[i] >> 32));
                        }
                    }
                    rem.norm();
                    add.norm();
                    return CharSet::unite(CharSet::subtract(s, rem), add);
                }

            private:
                bool unicode_;
                Vector<std::uint64_t> pairs_;  // the character of a group that stands for it << 32 | another one of it
                Vector<std::uint64_t> groups_; // a character that is in a group << 32 | where the group begins in pairs_
                CharSet domain_;
            };

            inline const Equiv &equiv(bool unicode)
            {
                static const Equiv plain(false);
                static const Equiv uni_(true);
                return unicode ? uni_ : plain;
            }

            inline bool is_line_term(std::uint32_t c) noexcept
            {
                return c == '\n' || c == '\r' || c == 0x2028 || c == 0x2029;
            }

            inline bool is_ascii_word(std::uint32_t c) noexcept
            {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
            }

            inline bool is_id_start(std::uint32_t cp)
            {
                static const std::size_t idx = bin_index("ID_Start");
                return cp == '$' || cp == '_' || bin_contains(idx, cp);
            }

            inline bool is_id_continue(std::uint32_t cp)
            {
                static const std::size_t idx = bin_index("ID_Continue");
                return cp == '$' || cp == 0x200C || cp == 0x200D || bin_contains(idx, cp);
            }

            inline void append_utf8(String &out, std::uint32_t cp)
            {
                char b[4];
                std::size_t n = utf8_encode(cp, b);
                out.append(b, n);
            }

            enum NodeKind : std::uint8_t
            {
                N_Empty,
                N_Char,
                N_Any,
                N_Class,
                N_Concat,
                N_Alt,
                N_Repeat,
                N_Group,
                N_Backref,
                N_Assert,
                N_Look
            };

            enum AssertKind : std::uint8_t
            {
                As_Bol,
                As_BolMulti,
                As_Eol,
                As_EolMulti,
                As_WordB,
                As_NotWordB,
                As_WordBX,
                As_NotWordBX
            };

            enum LookKind : std::uint8_t
            {
                L_Ahead = 0,
                L_NegAhead = 1,
                L_Behind = 2,
                L_NegBehind = 3
            };

            struct Node
            {
                std::uint8_t kind;
                std::uint8_t flag;
                std::int32_t a;
                std::int32_t b;
                std::int32_t child;
                std::int32_t next;
                std::int32_t minw;
                std::int32_t sz;
                std::int32_t glo;
                std::int32_t ghi;
            };

            enum Op : std::uint8_t
            {
                Op_Char,
                Op_Char2,
                Op_Class,
                Op_Any,
                Op_AnyNoNL,
                Op_Split,
                Op_Jmp,
                Op_Save,
                Op_Match,
                Op_Assert,
                Op_Backref,
                Op_Reset,
                Op_SimpleRep,
                Op_RepInit,
                Op_RepEnter,
                Op_RepBegin,
                Op_RepNext,
                Op_LookStart,
                Op_LookEnd
            };

            struct Inst
            {
                std::uint8_t op;
                std::uint8_t arg;
                std::uint16_t split;
                std::int32_t x;
                std::int32_t y;
            };

            struct RepInfo
            {
                std::int32_t min;
                std::int32_t max;
                std::int32_t glo;
                std::int32_t ghi;
                bool lazy;
                bool whole = false; // what follows cannot begin in what it takes: there is no going back to fewer (PCRE2: auto-possessification)
            };

            struct Program
            {
                Vector<Inst> code;
                Vector<ClassSet> classes;
                Vector<RepInfo> reps;
                Vector<String> names;
                std::size_t ngroups;
                std::size_t nsplits;
                bool memo_ok;
                bool anchored;
                bool unicode;
                bool icase;
                std::size_t min_len;

                /* What may be at each of the first `looks` places of a match (V8: BoyerMooreLookahead): bit k of may[c] is the character
                ** c k places on, may_high every one from U+0100 on. 0 looks: a match can begin anywhere. */
                static constexpr int kLooks = 3;
                int looks;
                unsigned char may_high;
                unsigned char may[256];
                /* the same for 16 characters at a time (V8: SkipUntilBitInTable): for those below 128, bit h of nibble[k][l] is the
                ** character h << 4 | l; over[k] is 0xFF when there may be one of the others */
                unsigned char nibble[kLooks][16];
                unsigned char over[kLooks];

                Program()
                    : ngroups(0), nsplits(0), memo_ok(false), anchored(false), unicode(false), icase(false), min_len(0), looks(0), may_high(0),
                      may(), nibble(), over()
                {
                }

                template <typename Unit>
                unsigned may_at(Unit c) const noexcept
                {
                    return sizeof(Unit) > 1 && c >= 256 ? may_high : may[c & 255];
                }

                /* can a match begin at s, with min_len characters there? (looks > 0) */
                template <typename Unit>
                bool begins(const Unit *s) const noexcept
                {
                    return (may_at(s[0]) & 1) && (looks < 2 || ((may_at(s[1]) & 2) && (looks < 3 || (may_at(s[2]) & 4))));
                }

#if defined(CT_JSREGEX_SSSE3)
                template <typename Unit>
                __attribute__((target("ssse3"), always_inline)) __m128i bytes_at(const Unit *s) const noexcept
                {
                    const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s));
                    if (sizeof(Unit) == 1)
                        return a;
                    /* (a unit above 255 as 255) */
                    const __m128i top = _mm_set1_epi16(static_cast<short>(0xFF00)), b = _mm_loadu_si128(reinterpret_cast<const __m128i *>(s + 8));
                    return _mm_packus_epi16(_mm_subs_epu16(_mm_adds_epu16(a, top), top), _mm_subs_epu16(_mm_adds_epu16(b, top), top));
                }

                /* from pos on, past the blocks of 16 places where no match begins */
                template <typename Unit>
                __attribute__((target("ssse3"), noinline)) std::size_t skip_blocks(const Unit *s, std::size_t pos, std::size_t n) const noexcept
                {
                    const __m128i low = _mm_set1_epi8(15), zero = _mm_setzero_si128();
                    const __m128i bit = _mm_setr_epi8(1, 2, 4, 8, 16, 32, 64, static_cast<char>(128), 0, 0, 0, 0, 0, 0, 0, 0);
                    __m128i table[kLooks], high[kLooks];
                    for (int k = 0; k < looks; ++k)
                    {
                        table[k] = _mm_loadu_si128(reinterpret_cast<const __m128i *>(nibble[k]));
                        high[k] = _mm_set1_epi8(static_cast<char>(over[k]));
                    }
                    for (; pos + 16 + static_cast<std::size_t>(looks - 1) <= n; pos += 16)
                    {
                        __m128i no = zero; /* where one of the places has what it cannot have */
                        for (int k = 0; k < looks; ++k)
                        {
                            const __m128i v = bytes_at(s + pos + k);
                            const __m128i in = _mm_and_si128(_mm_shuffle_epi8(table[k], _mm_and_si128(v, low)),
                                                             _mm_shuffle_epi8(bit, _mm_and_si128(_mm_srli_epi16(v, 4), low)));
                            no = _mm_or_si128(no, _mm_cmpeq_epi8(_mm_or_si128(in, _mm_and_si128(high[k], _mm_cmplt_epi8(v, zero))), zero));
                        }
                        const unsigned hits = static_cast<unsigned>(_mm_movemask_epi8(no)) ^ 0xFFFFu;
                        if (hits)
                            return pos + static_cast<std::size_t>(__builtin_ctz(hits));
                    }
                    return pos;
                }
#endif

                /* the first place from pos on where a match may begin, or n: there is none (looks > 0) */
                template <typename Unit>
                std::size_t next_start(const Unit *s, std::size_t pos, std::size_t n) const noexcept
                {
                    while (pos < n && n - pos >= min_len)
                    {
                        if (begins(s + pos))
                            return pos;
                        ++pos;
#if defined(CT_JSREGEX_SSSE3)
                        if (n - pos >= 16 + kLooks && __builtin_cpu_supports("ssse3"))
                            pos = skip_blocks(s, pos, n);
#endif
                    }
                    return n;
                }
            };

            inline std::int32_t sat_add(std::int32_t a, std::int32_t b) noexcept
            {
                std::int64_t v = static_cast<std::int64_t>(a) + b;
                return v > kSat ? kSat : static_cast<std::int32_t>(v);
            }

            inline std::int32_t sat_mul(std::int64_t a, std::int64_t b) noexcept
            {
                std::int64_t v = a * b;
                return v > kSat ? kSat : static_cast<std::int32_t>(v);
            }

            class Parser
            {
            public:
                Parser(const char16_t *p, std::size_t n, unsigned flags, Program &prog, Vector<Node> &nodes)
                    : p_(p), n_(n), i_(0), icase_((flags & F_IgnoreCase) != 0), multi_((flags & F_Multiline) != 0), dotall_((flags & F_DotAll) != 0),
                      vmode_((flags & F_UnicodeSets) != 0),
                      uni_((flags & (F_Unicode | F_UnicodeSets)) != 0), prog_(prog), nodes_(nodes), err_(nullptr),
                      err_off_(0), depth_(0), ngroups_(0), total_groups_(0), has_named_(false), root_(-1)
                {
                    prog_.names.push_back(String());
                }

                bool parse()
                {
                    prescan();
                    root_ = parse_alt();
                    if (needs_reparse_)
                    {
                        named_state_ = new NamedState();
                        named_state_->group_paths.push_back(Vector<Branch>());
                        prog_.names.clear();
                        prog_.names.push_back(String());
                        prog_.classes.clear();
                        nodes_.clear();
                        refs_.clear();
                        i_ = 0;
                        depth_ = 0;
                        ngroups_ = 0;
                        err_ = nullptr;
                        err_off_ = 0;
                        root_ = parse_alt();
                    }
                    if (err_)
                        return false;
                    if (i_ < n_)
                    {
                        fail("Unmatched ')'");
                        return false;
                    }
                    for (std::size_t k = 0; k < refs_.size(); ++k)
                    {
                        int found = -1;
                        int count = 0;
                        for (std::size_t g = 1; g < prog_.names.size(); ++g)
                            if (StringView(prog_.names[g]) == StringView(refs_[k].name))
                            {
                                found = static_cast<int>(g);
                                ++count;
                            }
                        if (found < 0)
                        {
                            fail("Invalid named capture referenced");
                            return false;
                        }
                        nodes_[static_cast<std::size_t>(refs_[k].node)].a = found;
                        nodes_[static_cast<std::size_t>(refs_[k].node)].b = count > 1;
                    }
                    prog_.ngroups = static_cast<std::size_t>(ngroups_);
                    return true;
                }

                int root() const noexcept { return root_; }
                const char *error() const noexcept { return err_; }
                std::size_t error_offset() const noexcept { return err_off_; }
                ~Parser() { delete named_state_; }

            private:
                struct NamedRef
                {
                    int node;
                    String name;
                };

                struct Branch
                {
                    int id;
                    int alternative;
                };

                struct NamedState
                {
                    Vector<Branch> path;
                    Vector<Vector<Branch>> group_paths;
                    int next_branch = 0;
                };

                struct Atom
                {
                    bool is_set;
                    std::uint32_t cp;
                    CharSet set;
                    Atom() : is_set(false), cp(0) {}
                };

                struct Opnd
                {
                    CharSet set;
                    Vector<Vector<std::uint32_t>> strs;
                    bool mcs;
                    bool unsup;
                    Opnd() : mcs(false), unsup(false) {}
                };

                const char16_t *p_;
                std::size_t n_;
                std::size_t i_;
                bool icase_;
                bool multi_;
                bool dotall_;
                bool vmode_;
                bool uni_;
                std::uint32_t smask_ = 0;
                Program &prog_;
                Vector<Node> &nodes_;
                const char *err_;
                std::size_t err_off_;
                int depth_;
                int ngroups_;
                int total_groups_;
                bool has_named_;
                int root_;
                Vector<NamedRef> refs_;
                NamedState *named_state_ = nullptr;
                bool needs_reparse_ = false;

                void fail(const char *msg)
                {
                    if (!err_)
                    {
                        err_ = msg;
                        err_off_ = i_ < n_ ? i_ : n_;
                    }
                }

                static bool is_high(std::uint32_t c) noexcept { return c >= 0xD800 && c <= 0xDBFF; }
                static bool is_low(std::uint32_t c) noexcept { return c >= 0xDC00 && c <= 0xDFFF; }

                std::uint32_t read_cp()
                {
                    std::uint32_t c = p_[i_++];
                    if (uni_ && is_high(c) && i_ < n_ && is_low(p_[i_]))
                    {
                        c = 0x10000 + ((c - 0xD800) << 10) + (p_[i_] - 0xDC00);
                        ++i_;
                    }
                    return c;
                }

                bool at(std::size_t k, char c) const noexcept
                {
                    return k < n_ && p_[k] == static_cast<char16_t>(c);
                }

                static bool is_digit(std::uint32_t c) noexcept { return c >= '0' && c <= '9'; }

                static bool in_set(const char *set, std::uint32_t c) noexcept
                {
                    return c != 0 && c < 128 && std::strchr(set, static_cast<int>(c)) != nullptr;
                }

                void prescan()
                {
                    int depth = 0;
                    for (std::size_t k = 0; k < n_; ++k)
                    {
                        char16_t c = p_[k];
                        if (c == '\\')
                            ++k;
                        else if (c == '[')
                        {
                            ++depth;
                            while (++k < n_)
                            {
                                if (p_[k] == '\\')
                                    ++k;
                                else if (p_[k] == '[' && vmode_)
                                    ++depth;
                                else if (p_[k] == ']' && --depth == 0)
                                    break;
                            }
                            depth = 0;
                        }
                        else if (c == '(')
                        {
                            if (!at(k + 1, '?'))
                                ++total_groups_;
                            else if (at(k + 2, '<') && !at(k + 3, '=') && !at(k + 3, '!'))
                            {
                                ++total_groups_;
                                has_named_ = true;
                            }
                        }
                    }
                }

                int new_node(std::uint8_t kind, std::uint8_t flag, std::int32_t a, std::int32_t b, std::int32_t child)
                {
                    Node nd;
                    nd.kind = kind;
                    nd.flag = flag;
                    nd.a = a;
                    nd.b = b;
                    nd.child = child;
                    nd.next = -1;
                    nd.minw = 0;
                    nd.sz = 1;
                    nd.glo = 0x7FFFFFFF;
                    nd.ghi = -1;
                    nodes_.push_back(nd);
                    return static_cast<int>(nodes_.size()) - 1;
                }

                int leaf(std::uint8_t kind, std::int32_t a)
                {
                    int n = new_node(kind, 0, a, 0, -1);
                    if (kind == N_Char || kind == N_Any || kind == N_Class)
                        nodes_[static_cast<std::size_t>(n)].minw = 1;
                    if (kind == N_Char || kind == N_Backref || kind == N_Assert)
                        nodes_[static_cast<std::size_t>(n)].flag = icase_ ? 2 : 0;
                    else if (kind == N_Any)
                        nodes_[static_cast<std::size_t>(n)].flag = dotall_ ? 4 : 0;
                    return n;
                }

                int make_class(const CharSet &set)
                {
                    if (set.r.size() == 1 && set.r[0].lo == set.r[0].hi)
                        return leaf(N_Char, static_cast<std::int32_t>(set.r[0].lo));
                    ClassSet cs;
                    cs.build(set);
                    prog_.classes.push_back(static_cast<ClassSet &&>(cs));
                    return leaf(N_Class, static_cast<std::int32_t>(prog_.classes.size()) - 1);
                }

                void merge_groups(Node &dst, const Node &src) const
                {
                    if (src.glo < dst.glo)
                        dst.glo = src.glo;
                    if (src.ghi > dst.ghi)
                        dst.ghi = src.ghi;
                }

                int make_list(std::uint8_t kind, const Vector<int> &items)
                {
                    int n = new_node(kind, 0, 0, 0, items[0]);
                    std::int32_t minw = kind == N_Alt ? kSat : 0, sz = kind == N_Alt ? 2 : 0;
                    Node acc = nodes_[static_cast<std::size_t>(n)];
                    for (std::size_t k = 0; k < items.size(); ++k)
                    {
                        Node &c = nodes_[static_cast<std::size_t>(items[k])];
                        c.next = k + 1 < items.size() ? items[k + 1] : -1;
                        if (kind == N_Alt)
                        {
                            if (c.minw < minw)
                                minw = c.minw;
                            sz = sat_add(sz, sat_add(c.sz, 2));
                        }
                        else
                        {
                            minw = sat_add(minw, c.minw);
                            sz = sat_add(sz, c.sz);
                        }
                        merge_groups(acc, c);
                    }
                    Node &nd = nodes_[static_cast<std::size_t>(n)];
                    nd.minw = minw;
                    nd.sz = sz;
                    nd.glo = acc.glo;
                    nd.ghi = acc.ghi;
                    return n;
                }

                int make_group(int idx, int body)
                {
                    int n = new_node(N_Group, 0, idx, 0, body);
                    Node &nd = nodes_[static_cast<std::size_t>(n)];
                    const Node &c = nodes_[static_cast<std::size_t>(body)];
                    nd.minw = c.minw;
                    nd.sz = sat_add(c.sz, 2);
                    nd.glo = idx;
                    nd.ghi = c.ghi > idx ? c.ghi : idx;
                    return n;
                }

                int make_look(int kind, int body)
                {
                    int n = new_node(N_Look, 0, kind, 0, body);
                    Node &nd = nodes_[static_cast<std::size_t>(n)];
                    const Node &c = nodes_[static_cast<std::size_t>(body)];
                    nd.sz = sat_add(c.sz, 2);
                    nd.glo = c.glo;
                    nd.ghi = c.ghi;
                    return n;
                }

                int make_repeat(int min, int max, bool lazy, int body)
                {
                    int n = new_node(N_Repeat, lazy ? 1 : 0, min, max, body);
                    Node &nd = nodes_[static_cast<std::size_t>(n)];
                    const Node &c = nodes_[static_cast<std::size_t>(body)];
                    nd.minw = sat_mul(min, c.minw);
                    std::int64_t copies = static_cast<std::int64_t>(min) + (max < 0 ? 1 : max - min);
                    nd.sz = sat_add(sat_mul(copies, c.sz), 6);
                    nd.glo = c.glo;
                    nd.ghi = c.ghi;
                    return n;
                }

                int parse_alt()
                {
                    if (++depth_ > kMaxDepth)
                    {
                        fail("Regular expression too large");
                        return -1;
                    }
                    Vector<int> alts;
                    if (named_state_)
                        named_state_->path.push_back(Branch{named_state_->next_branch++, 0});
                    for (;;)
                    {
                        int c = parse_concat();
                        if (err_)
                            return -1;
                        alts.push_back(c);
                        if (i_ < n_ && p_[i_] == '|')
                        {
                            ++i_;
                            if (named_state_)
                                ++named_state_->path.back().alternative;
                            continue;
                        }
                        break;
                    }
                    --depth_;
                    if (named_state_)
                        named_state_->path.pop_back();
                    if (alts.size() == 1)
                        return alts[0];
                    return make_list(N_Alt, alts);
                }

                int parse_concat()
                {
                    Vector<int> items;
                    while (i_ < n_ && p_[i_] != '|' && p_[i_] != ')')
                    {
                        int t = parse_term();
                        if (err_)
                            return -1;
                        items.push_back(t);
                    }
                    if (items.empty())
                        return leaf(N_Empty, 0);
                    if (items.size() == 1)
                        return items[0];
                    return make_list(N_Concat, items);
                }

                bool interval_at(std::size_t k, std::int64_t &mn, std::int64_t &mx, std::size_t &end) const
                {
                    if (!at(k, '{'))
                        return false;
                    ++k;
                    std::size_t d0 = k;
                    std::int64_t a = 0;
                    while (k < n_ && is_digit(p_[k]))
                    {
                        a = a * 10 + (p_[k] - '0');
                        if (a > 0x7FFFFFFF)
                            a = 0x7FFFFFFF;
                        ++k;
                    }
                    if (k == d0)
                        return false;
                    std::int64_t b = a;
                    if (at(k, ','))
                    {
                        ++k;
                        std::size_t d1 = k;
                        b = 0;
                        while (k < n_ && is_digit(p_[k]))
                        {
                            b = b * 10 + (p_[k] - '0');
                            if (b > 0x7FFFFFFF)
                                b = 0x7FFFFFFF;
                            ++k;
                        }
                        if (k == d1)
                            b = -1;
                    }
                    if (!at(k, '}'))
                        return false;
                    mn = a;
                    mx = b;
                    end = k + 1;
                    return true;
                }

                void bad_quantifier()
                {
                    if (i_ >= n_)
                        return;
                    char16_t c = p_[i_];
                    if (c == '*' || c == '+' || c == '?')
                    {
                        fail("Invalid quantifier");
                        return;
                    }
                    if (c != '{')
                        return;
                    std::int64_t a, b;
                    std::size_t e;
                    if (interval_at(i_, a, b, e))
                        fail(b >= 0 && a > b ? "numbers out of order in {} quantifier" : "Invalid quantifier");
                    else if (uni_)
                        fail("Incomplete quantifier");
                }

                int parse_quantifier(int atom)
                {
                    char16_t c = p_[i_];
                    std::int64_t mn, mx;
                    if (c == '*')
                    {
                        mn = 0;
                        mx = -1;
                        ++i_;
                    }
                    else if (c == '+')
                    {
                        mn = 1;
                        mx = -1;
                        ++i_;
                    }
                    else if (c == '?')
                    {
                        mn = 0;
                        mx = 1;
                        ++i_;
                    }
                    else
                    {
                        std::size_t e;
                        if (!interval_at(i_, mn, mx, e))
                        {
                            if (uni_)
                                fail("Incomplete quantifier");
                            return atom;
                        }
                        if (mx >= 0 && mn > mx)
                        {
                            fail("numbers out of order in {} quantifier");
                            return atom;
                        }
                        i_ = e;
                    }
                    bool lazy = false;
                    if (i_ < n_ && p_[i_] == '?')
                    {
                        lazy = true;
                        ++i_;
                    }
                    return make_repeat(static_cast<int>(mn), static_cast<int>(mx), lazy, atom);
                }

                int parse_term()
                {
                    std::uint32_t c = p_[i_];
                    int atom = -1;
                    bool quant = true, look = false;
                    switch (c)
                    {
                    case '^':
                        ++i_;
                        atom = leaf(N_Assert, multi_ ? As_BolMulti : As_Bol);
                        quant = false;
                        break;
                    case '$':
                        ++i_;
                        atom = leaf(N_Assert, multi_ ? As_EolMulti : As_Eol);
                        quant = false;
                        break;
                    case '(':
                        atom = parse_group(quant, look);
                        break;
                    case '.':
                        ++i_;
                        atom = leaf(N_Any, 0);
                        break;
                    case '\\':
                        atom = parse_atom_escape();
                        if (atom >= 0 && nodes_[static_cast<std::size_t>(atom)].kind == N_Assert)
                            quant = false;
                        break;
                    case '[':
                        atom = vmode_ ? parse_class_v() : parse_class();
                        break;
                    case '*':
                    case '+':
                    case '?':
                        fail("Nothing to repeat");
                        return -1;
                    case '{':
                    {
                        std::int64_t a, b;
                        std::size_t e;
                        if (interval_at(i_, a, b, e))
                            fail("Nothing to repeat");
                        else if (uni_)
                            fail("Lone quantifier brackets");
                        else
                        {
                            ++i_;
                            atom = leaf(N_Char, '{');
                        }
                        break;
                    }
                    case '}':
                    case ']':
                        if (uni_)
                        {
                            fail("Lone quantifier brackets");
                            return -1;
                        }
                        ++i_;
                        atom = leaf(N_Char, static_cast<std::int32_t>(c));
                        break;
                    default:
                        atom = leaf(N_Char, static_cast<std::int32_t>(read_cp()));
                        break;
                    }
                    if (err_ || atom < 0)
                        return -1;
                    if (quant)
                    {
                        if (i_ < n_ && (p_[i_] == '*' || p_[i_] == '+' || p_[i_] == '?' || p_[i_] == '{'))
                            atom = parse_quantifier(atom);
                    }
                    else if (look)
                        bad_quantifier();
                    return err_ ? -1 : atom;
                }

                int parse_group(bool &quant, bool &look)
                {
                    ++i_;
                    int idx = 0, lk = -1;
                    if (i_ < n_ && p_[i_] == '?')
                    {
                        char16_t c = i_ + 1 < n_ ? p_[i_ + 1] : 0;
                        if (c == ':')
                            i_ += 2;
                        else if (c == '=' || c == '!')
                        {
                            lk = c == '=' ? L_Ahead : L_NegAhead;
                            i_ += 2;
                        }
                        else if (c == '<' && (at(i_ + 2, '=') || at(i_ + 2, '!')))
                        {
                            lk = at(i_ + 2, '=') ? L_Behind : L_NegBehind;
                            i_ += 3;
                        }
                        else if (c == '<')
                        {
                            i_ += 2;
                            String name;
                            if (!parse_name(name))
                                return -1;
                            for (std::size_t g = 1; g < prog_.names.size(); ++g)
                                if (StringView(prog_.names[g]) == StringView(name))
                                {
                                    if (!named_state_)
                                    {
                                        needs_reparse_ = true;
                                        fail("Duplicate capture group name");
                                        return -1;
                                    }
                                    bool disjoint = false;
                                    for (std::size_t branch = 0; branch < named_state_->path.size(); ++branch)
                                        for (std::size_t previous = 0; previous < named_state_->group_paths[g].size(); ++previous)
                                            if (named_state_->path[branch].id == named_state_->group_paths[g][previous].id && named_state_->path[branch].alternative != named_state_->group_paths[g][previous].alternative)
                                                disjoint = true;
                                    if (!disjoint)
                                    {
                                        fail("Duplicate capture group name");
                                        return -1;
                                    }
                                }
                            idx = ++ngroups_;
                            prog_.names.push_back(static_cast<String &&>(name));
                            if (named_state_)
                                named_state_->group_paths.push_back(named_state_->path);
                        }
                        else if (c == '-' || c == 'i' || c == 'm' || c == 's')
                        {
                            bool nic, nml, nda;
                            if (!parse_modifiers(nic, nml, nda))
                                return -1;
                            bool oic = icase_, oml = multi_, oda = dotall_;
                            icase_ = nic;
                            multi_ = nml;
                            dotall_ = nda;
                            int mbody = parse_alt();
                            icase_ = oic;
                            multi_ = oml;
                            dotall_ = oda;
                            if (err_)
                                return -1;
                            if (i_ >= n_ || p_[i_] != ')')
                            {
                                fail("Unterminated group");
                                return -1;
                            }
                            ++i_;
                            return mbody;
                        }
                        else
                        {
                            fail("Invalid group");
                            return -1;
                        }
                    }
                    else
                    {
                        idx = ++ngroups_;
                        prog_.names.push_back(String());
                        if (named_state_)
                            named_state_->group_paths.push_back(Vector<Branch>());
                    }
                    int body = parse_alt();
                    if (err_)
                        return -1;
                    if (i_ >= n_ || p_[i_] != ')')
                    {
                        fail("Unterminated group");
                        return -1;
                    }
                    ++i_;
                    if (lk >= 0)
                    {
                        quant = (lk == L_Ahead || lk == L_NegAhead) && !uni_;
                        look = !quant;
                        return make_look(lk, body);
                    }
                    return idx ? make_group(idx, body) : body;
                }

                bool parse_modifiers(bool &ic, bool &ml, bool &da)
                {
                    ++i_;
                    unsigned add = 0, rem = 0;
                    bool neg = false, any = false;
                    for (;;)
                    {
                        if (i_ >= n_)
                        {
                            fail("Invalid group");
                            return false;
                        }
                        char16_t c = p_[i_];
                        if (c == ':')
                        {
                            ++i_;
                            break;
                        }
                        if (c == '-')
                        {
                            if (neg)
                            {
                                fail("Multiple dashes in flag group");
                                return false;
                            }
                            neg = true;
                            ++i_;
                            continue;
                        }
                        unsigned bit = c == 'i' ? 1u : c == 'm' ? 2u : c == 's' ? 4u : 0u;
                        if (!bit)
                        {
                            fail(neg && !any && (c == '=' || c == '!' || c == '<') ? "Invalid flag group" : "Invalid group"); /* (as V8 says it) */
                            return false;
                        }
                        if ((add | rem) & bit)
                        {
                            fail("Repeated flag in flag group");
                            return false;
                        }
                        (neg ? rem : add) |= bit;
                        any = true;
                        ++i_;
                    }
                    if (neg && !any)
                    {
                        fail("Invalid flag group");
                        return false;
                    }
                    ic = (add & 1u) ? true : (rem & 1u) ? false : icase_;
                    ml = (add & 2u) ? true : (rem & 2u) ? false : multi_;
                    da = (add & 4u) ? true : (rem & 4u) ? false : dotall_;
                    return true;
                }

                bool parse_name(String &out)
                {
                    for (;;)
                    {
                        if (i_ >= n_)
                        {
                            fail("Invalid capture group name");
                            return false;
                        }
                        if (p_[i_] == '>')
                        {
                            ++i_;
                            break;
                        }
                        std::uint32_t cp;
                        if (p_[i_] == '\\')
                        {
                            if (!at(i_ + 1, 'u'))
                            {
                                fail("Invalid capture group name");
                                return false;
                            }
                            i_ += 2;
                            if (!parse_u_escape(true, cp))
                            {
                                fail("Invalid Unicode escape");
                                return false;
                            }
                        }
                        else
                        {
                            cp = p_[i_++];
                            if (is_high(cp) && i_ < n_ && is_low(p_[i_]))
                            {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (p_[i_] - 0xDC00);
                                ++i_;
                            }
                        }
                        if (!(out.size() == 0 ? is_id_start(cp) : is_id_continue(cp)))
                        {
                            fail("Invalid capture group name");
                            return false;
                        }
                        append_utf8(out, cp);
                    }
                    if (out.size() == 0)
                    {
                        fail("Invalid capture group name");
                        return false;
                    }
                    return true;
                }

                bool hex_at(std::size_t k, int count, std::uint32_t &v) const
                {
                    v = 0;
                    for (int d = 0; d < count; ++d)
                    {
                        if (k + d >= n_)
                            return false;
                        int h = p_[k + d] < 128 ? hex_value(static_cast<unsigned char>(p_[k + d])) : -1;
                        if (h < 0)
                            return false;
                        v = v * 16 + static_cast<std::uint32_t>(h);
                    }
                    return true;
                }

                bool parse_u_escape(bool force, std::uint32_t &cp)
                {
                    bool u = force || uni_;
                    if (u && at(i_, '{'))
                    {
                        std::size_t k = i_ + 1;
                        std::uint64_t v = 0;
                        std::size_t d0 = k;
                        while (k < n_ && p_[k] < 128 && hex_value(static_cast<unsigned char>(p_[k])) >= 0)
                        {
                            v = v * 16 + static_cast<std::uint64_t>(hex_value(static_cast<unsigned char>(p_[k])));
                            if (v > kMaxCp)
                                return false;
                            ++k;
                        }
                        if (k == d0 || !at(k, '}'))
                            return false;
                        cp = static_cast<std::uint32_t>(v);
                        i_ = k + 1;
                        return true;
                    }
                    std::uint32_t v;
                    if (!hex_at(i_, 4, v))
                        return false;
                    i_ += 4;
                    if (u && is_high(v) && at(i_, '\\') && at(i_ + 1, 'u'))
                    {
                        std::uint32_t lo;
                        if (hex_at(i_ + 2, 4, lo) && is_low(lo))
                        {
                            v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
                            i_ += 6;
                        }
                    }
                    cp = v;
                    return true;
                }

                void octal_escape(std::uint32_t &cp)
                {
                    std::uint32_t v = p_[i_++] - '0';
                    if (i_ < n_ && p_[i_] >= '0' && p_[i_] <= '7')
                    {
                        v = v * 8 + (p_[i_++] - '0');
                        if (v < 32 && i_ < n_ && p_[i_] >= '0' && p_[i_] <= '7')
                            v = v * 8 + (p_[i_++] - '0');
                    }
                    cp = v;
                }

                CharSet space_set() const
                {
                    CharSet s;
                    s.add(9, 13);
                    s.add(32, 32);
                    s.add(0xA0, 0xA0);
                    s.add(0x1680, 0x1680);
                    s.add(0x2000, 0x200A);
                    s.add(0x2028, 0x2029);
                    s.add(0x202F, 0x202F);
                    s.add(0x205F, 0x205F);
                    s.add(0x3000, 0x3000);
                    s.add(0xFEFF, 0xFEFF);
                    s.norm();
                    return s;
                }

                CharSet finish_set(CharSet base, bool neg) const
                {
                    base.norm();
                    if (vmode_ && icase_)
                    {
                        const Equiv &e = equiv(true);
                        base = e.fold(base);
                        if (neg)
                            base = CharSet::subtract(base.complement(), e.domain());
                        return base;
                    }
                    return neg ? base.complement() : base;
                }

                CharSet escape_set(char16_t c) const
                {
                    CharSet s;
                    char16_t l = static_cast<char16_t>(c | 32);
                    if (l == 'd')
                        s.add('0', '9');
                    else if (l == 's')
                        s = space_set();
                    else
                    {
                        s.add('a', 'z');
                        s.add('A', 'Z');
                        s.add('0', '9');
                        s.add('_', '_');
                        if (uni_ && icase_)
                        {
                            s.add(0x17F, 0x17F);
                            s.add(0x212A, 0x212A);
                        }
                    }
                    return finish_set(s, c != l);
                }

                bool parse_property(bool neg, bool in_class, CharSet &set, bool &strings)
                {
                    strings = false;
                    std::size_t j = i_;
                    bool ok = at(j, '{');
                    char nbuf[64], vbuf[64];
                    std::size_t nl = 0, vl = 0;
                    bool hasv = false;
                    if (ok)
                    {
                        ++j;
                        while (j < n_ && p_[j] != '}')
                        {
                            char16_t c = p_[j];
                            if (c == '=' && !hasv)
                                hasv = true;
                            else if (c < 128 && (is_digit(c) || c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
                            {
                                if ((hasv ? vl : nl) >= 63)
                                {
                                    ok = false;
                                    break;
                                }
                                (hasv ? vbuf[vl++] : nbuf[nl++]) = static_cast<char>(c);
                            }
                            else
                            {
                                ok = false;
                                break;
                            }
                            ++j;
                        }
                        if (ok && (j >= n_ || nl == 0 || (hasv && vl == 0)))
                            ok = false;
                    }
                    PropResult r = P_Invalid;
                    CharSet raw;
                    if (ok)
                        r = property_set(nbuf, nl, vbuf, vl, hasv, raw, smask_);
                    if (r == P_Strings && (!vmode_ || neg))
                        r = P_Invalid;
                    if (r == P_Invalid)
                    {
                        fail(in_class ? "Invalid property name in character class" : "Invalid property name");
                        return false;
                    }
                    i_ = j + 1;
                    if (r == P_Strings)
                    {
                        strings = true;
                        return true;
                    }
                    set = finish_set(raw, neg);
                    return true;
                }

                bool escape(bool in_class, bool &is_set, std::uint32_t &cp, CharSet &set)
                {
                    is_set = false;
                    if (i_ + 1 >= n_)
                    {
                        fail("\\ at end of pattern");
                        return false;
                    }
                    std::uint32_t c = p_[i_ + 1];
                    switch (c)
                    {
                    case 'd':
                    case 'D':
                    case 's':
                    case 'S':
                    case 'w':
                    case 'W':
                        i_ += 2;
                        is_set = true;
                        set = escape_set(static_cast<char16_t>(c));
                        return true;
                    case 'p':
                    case 'P':
                        if (uni_)
                        {
                            i_ += 2;
                            bool strings;
                            if (!parse_property(c == 'P', in_class, set, strings))
                                return false;
                            is_set = true;
                            if (strings)
                                fail("unsupported");
                            return !err_;
                        }
                        break;
                    case 't':
                        cp = 9;
                        i_ += 2;
                        return true;
                    case 'n':
                        cp = 10;
                        i_ += 2;
                        return true;
                    case 'v':
                        cp = 11;
                        i_ += 2;
                        return true;
                    case 'f':
                        cp = 12;
                        i_ += 2;
                        return true;
                    case 'r':
                        cp = 13;
                        i_ += 2;
                        return true;
                    case 'c':
                    {
                        std::uint32_t l = i_ + 2 < n_ ? p_[i_ + 2] : 0;
                        if ((l >= 'a' && l <= 'z') || (l >= 'A' && l <= 'Z'))
                        {
                            cp = l % 32;
                            i_ += 3;
                            return true;
                        }
                        if (in_class && !uni_ && (is_digit(l) || l == '_'))
                        {
                            cp = l % 32;
                            i_ += 3;
                            return true;
                        }
                        if (uni_)
                        {
                            fail("Invalid Unicode escape");
                            return false;
                        }
                        cp = '\\';
                        ++i_;
                        return true;
                    }
                    case '0':
                        if (!(i_ + 2 < n_ && is_digit(p_[i_ + 2])))
                        {
                            cp = 0;
                            i_ += 2;
                            return true;
                        }
                        if (uni_)
                        {
                            fail(in_class ? "Invalid class escape" : "Invalid decimal escape");
                            return false;
                        }
                        ++i_;
                        octal_escape(cp);
                        return true;
                    case '1':
                    case '2':
                    case '3':
                    case '4':
                    case '5':
                    case '6':
                    case '7':
                    case '8':
                    case '9':
                        if (uni_)
                        {
                            fail(in_class && c < '8' ? "Invalid class escape" : "Invalid escape");
                            return false;
                        }
                        if (c >= '8')
                        {
                            cp = c;
                            i_ += 2;
                            return true;
                        }
                        ++i_;
                        octal_escape(cp);
                        return true;
                    case 'x':
                    {
                        std::uint32_t v;
                        if (hex_at(i_ + 2, 2, v))
                        {
                            cp = v;
                            i_ += 4;
                            return true;
                        }
                        if (uni_)
                        {
                            fail("Invalid escape");
                            return false;
                        }
                        cp = 'x';
                        i_ += 2;
                        return true;
                    }
                    case 'u':
                    {
                        i_ += 2;
                        if (parse_u_escape(false, cp))
                            return true;
                        if (uni_)
                        {
                            fail("Invalid Unicode escape");
                            return false;
                        }
                        cp = 'u';
                        return true;
                    }
                    case 'b':
                        if (in_class)
                        {
                            cp = 8;
                            i_ += 2;
                            return true;
                        }
                        break;
                    case '-':
                        if (in_class && uni_)
                        {
                            cp = '-';
                            i_ += 2;
                            return true;
                        }
                        break;
                    default:
                        break;
                    }
                    if (uni_)
                    {
                        if ((in_set("^$\\.*+?()[]{}|/", c)))
                        {
                            cp = c;
                            i_ += 2;
                            return true;
                        }
                        fail("Invalid escape");
                        return false;
                    }
                    if (c == 'k' && has_named_)
                    {
                        fail("Invalid escape");
                        return false;
                    }
                    cp = c;
                    i_ += 2;
                    return true;
                }

                int parse_atom_escape()
                {
                    if (i_ + 1 >= n_)
                    {
                        fail("\\ at end of pattern");
                        return -1;
                    }
                    std::uint32_t c = p_[i_ + 1];
                    if (c == 'b' || c == 'B')
                    {
                        i_ += 2;
                        return leaf(N_Assert, c == 'b' ? As_WordB : As_NotWordB);
                    }
                    if (c >= '1' && c <= '9')
                    {
                        std::size_t j = i_ + 1;
                        std::int64_t v = 0;
                        while (j < n_ && is_digit(p_[j]))
                        {
                            v = v * 10 + (p_[j] - '0');
                            if (v > 0x7FFFFFFF)
                                v = 0x7FFFFFFF;
                            ++j;
                        }
                        if (v <= total_groups_)
                        {
                            i_ = j;
                            return leaf(N_Backref, static_cast<std::int32_t>(v));
                        }
                    }
                    if (c == 'k' && (uni_ || has_named_))
                    {
                        if (!at(i_ + 2, '<'))
                        {
                            fail("Invalid named reference");
                            return -1;
                        }
                        i_ += 3;
                        NamedRef ref;
                        if (!parse_name(ref.name))
                            return -1;
                        ref.node = leaf(N_Backref, 0);
                        refs_.push_back(static_cast<NamedRef &&>(ref));
                        return refs_[refs_.size() - 1].node;
                    }
                    if (vmode_ && c == 'p')
                    {
                        Opnd o;
                        bool strings;
                        i_ += 2;
                        if (!parse_property(false, false, o.set, strings))
                            return -1;
                        if (strings)
                        {
                            load_strings(o);
                            return class_node(o);
                        }
                        if (icase_)
                            equiv(true).closure(o.set);
                        return make_class(o.set);
                    }
                    bool is_set;
                    std::uint32_t cp = 0;
                    CharSet set;
                    if (!escape(false, is_set, cp, set))
                        return -1;
                    if (is_set)
                    {
                        if (icase_)
                            equiv(uni_).closure(set);
                        return make_class(set);
                    }
                    return leaf(N_Char, static_cast<std::int32_t>(cp));
                }

                bool class_atom(Atom &a)
                {
                    if (p_[i_] == '\\')
                        return escape(true, a.is_set, a.cp, a.set);
                    a.cp = read_cp();
                    return true;
                }

                int finish_class(CharSet &set, bool neg)
                {
                    set.norm();
                    if (vmode_ && icase_)
                    {
                        if (neg)
                            set = CharSet::subtract(set.complement(), equiv(true).domain());
                        equiv(true).closure(set);
                    }
                    else
                    {
                        if (icase_)
                            equiv(uni_).closure(set);
                        if (neg)
                            set = set.complement();
                    }
                    return make_class(set);
                }

                int parse_class()
                {
                    ++i_;
                    bool neg = false;
                    if (i_ < n_ && p_[i_] == '^')
                    {
                        neg = true;
                        ++i_;
                    }
                    CharSet set;
                    for (;;)
                    {
                        if (i_ >= n_)
                        {
                            fail("Unterminated character class");
                            return -1;
                        }
                        if (p_[i_] == ']')
                        {
                            ++i_;
                            break;
                        }
                        Atom a;
                        if (!class_atom(a))
                            return -1;
                        if (i_ + 1 < n_ && p_[i_] == '-' && p_[i_ + 1] != ']')
                        {
                            ++i_;
                            Atom b;
                            if (!class_atom(b))
                                return -1;
                            if (a.is_set || b.is_set)
                            {
                                if (uni_)
                                {
                                    fail("Invalid character class");
                                    return -1;
                                }
                                if (a.is_set)
                                    set.add(a.set);
                                else
                                    set.add(a.cp, a.cp);
                                set.add('-', '-');
                                if (b.is_set)
                                    set.add(b.set);
                                else
                                    set.add(b.cp, b.cp);
                            }
                            else if (a.cp > b.cp)
                            {
                                fail("Range out of order in character class");
                                return -1;
                            }
                            else
                                set.add(a.cp, b.cp);
                        }
                        else if (a.is_set)
                            set.add(a.set);
                        else
                            set.add(a.cp, a.cp);
                    }
                    return finish_class(set, neg);
                }

                std::uint32_t fold_cp(std::uint32_t cp) const noexcept { return icase_ ? canon_fold(cp) : cp; }

                static bool strings_equal(const Vector<std::uint32_t> &a, const Vector<std::uint32_t> &b)
                {
                    if (a.size() != b.size())
                        return false;
                    for (std::size_t i = 0; i < a.size(); ++i)
                        if (a[i] != b[i])
                            return false;
                    return true;
                }

                static bool strings_has(const Vector<Vector<std::uint32_t>> &l, const Vector<std::uint32_t> &s)
                {
                    for (std::size_t i = 0; i < l.size(); ++i)
                        if (strings_equal(l[i], s))
                            return true;
                    return false;
                }

                bool class_set_char(std::uint32_t &cp)
                {
                    if (i_ >= n_)
                    {
                        fail("Unterminated character class");
                        return false;
                    }
                    std::uint32_t c = p_[i_];
                    if (c == '\\')
                    {
                        std::uint32_t d = i_ + 1 < n_ ? p_[i_ + 1] : 0;
                        if (in_set("&-!#%,:;<=>@`~", d))
                        {
                            cp = d;
                            i_ += 2;
                            return true;
                        }
                        bool is_set;
                        CharSet set;
                        if (!escape(true, is_set, cp, set))
                            return false;
                        if (is_set)
                        {
                            fail("Invalid escape");
                            return false;
                        }
                        return true;
                    }
                    if (in_set("()[]{}/-|", c))
                    {
                        fail("Invalid character in character class");
                        return false;
                    }
                    if (in_set("&!#$%*+,.:;<=>?@^`~", c) && at(i_ + 1, static_cast<char>(c)))
                    {
                        fail("Invalid set operation in character class");
                        return false;
                    }
                    cp = read_cp();
                    return true;
                }

                bool parse_q(Opnd &o)
                {
                    i_ += 3;
                    Vector<std::uint32_t> cur;
                    for (;;)
                    {
                        if (i_ >= n_)
                        {
                            fail("Unterminated character class");
                            return false;
                        }
                        if (p_[i_] == '|' || p_[i_] == '}')
                        {
                            bool last = p_[i_] == '}';
                            ++i_;
                            if (cur.size() == 1)
                                o.set.add(fold_cp(cur[0]), fold_cp(cur[0]));
                            else
                            {
                                o.mcs = true;
                                if (!strings_has(o.strs, cur))
                                    o.strs.push_back(cur);
                            }
                            cur.clear();
                            if (last)
                                break;
                            continue;
                        }
                        std::uint32_t cp;
                        if (!class_set_char(cp))
                            return false;
                        cur.push_back(fold_cp(cp));
                    }
                    o.set.norm();
                    return true;
                }

                bool class_operand(Opnd &o, bool &single, std::uint32_t &cp)
                {
                    single = false;
                    if (i_ >= n_)
                    {
                        fail("Unterminated character class");
                        return false;
                    }
                    std::uint32_t c = p_[i_];
                    if (c == '[')
                    {
                        if (!class_v(o))
                            return false;
                        return true;
                    }
                    if (c == '\\' && i_ + 1 < n_)
                    {
                        std::uint32_t d = p_[i_ + 1];
                        if (d == 'q')
                        {
                            if (!at(i_ + 2, '{'))
                            {
                                fail("Invalid escape");
                                return false;
                            }
                            return parse_q(o);
                        }
                        if (d == 'd' || d == 'D' || d == 's' || d == 'S' || d == 'w' || d == 'W' || d == 'p' || d == 'P')
                        {
                            bool is_set;
                            std::uint32_t dummy;
                            if (d == 'p' || d == 'P')
                            {
                                bool strings;
                                i_ += 2;
                                if (!parse_property(d == 'P', true, o.set, strings))
                                    return false;
                                if (strings)
                                    load_strings(o);
                                return true;
                            }
                            return escape(true, is_set, dummy, o.set);
                        }
                    }
                    if (!class_set_char(cp))
                        return false;
                    single = true;
                    return true;
                }

                bool class_v(Opnd &out)
                {
                    ++i_;
                    bool neg = false;
                    if (i_ < n_ && p_[i_] == '^')
                    {
                        neg = true;
                        ++i_;
                    }
                    Opnd acc;
                    int mode = 0, count = 0;
                    bool range_seen = false;
                    for (;;)
                    {
                        if (i_ >= n_)
                        {
                            fail("Unterminated character class");
                            return false;
                        }
                        if (p_[i_] == ']')
                        {
                            ++i_;
                            break;
                        }
                        char16_t c = p_[i_];
                        bool op = (c == '&' || c == '-') && at(i_ + 1, static_cast<char>(c));
                        if (op)
                        {
                            if (count == 0)
                            {
                                fail(c == '&' ? "Invalid set operation in character class" : "Invalid character in character class");
                                return false;
                            }
                            if (mode == 0 && count == 1 && !range_seen)
                                mode = c;
                            else if (mode != c)
                            {
                                fail("Invalid set operation in character class");
                                return false;
                            }
                            i_ += 2;
                            if (c == '&' && at(i_, '&'))
                            {
                                fail("Invalid character in character class");
                                return false;
                            }
                            Opnd o;
                            bool single;
                            std::uint32_t cp = 0;
                            if (!class_operand(o, single, cp))
                                return false;
                            if (single)
                                o.set.add(fold_cp(cp), fold_cp(cp));
                            o.set.norm();
                            if (c == '&')
                            {
                                acc.set = CharSet::intersect(acc.set, o.set);
                                Vector<Vector<std::uint32_t>> keep;
                                for (std::size_t k = 0; k < acc.strs.size(); ++k)
                                    if (strings_has(o.strs, acc.strs[k]))
                                        keep.push_back(acc.strs[k]);
                                acc.strs = static_cast<Vector<Vector<std::uint32_t>> &&>(keep);
                                acc.mcs = acc.mcs && o.mcs;
                            }
                            else
                            {
                                acc.set = CharSet::subtract(acc.set, o.set);
                                Vector<Vector<std::uint32_t>> keep;
                                for (std::size_t k = 0; k < acc.strs.size(); ++k)
                                    if (!strings_has(o.strs, acc.strs[k]))
                                        keep.push_back(acc.strs[k]);
                                acc.strs = static_cast<Vector<Vector<std::uint32_t>> &&>(keep);
                            }
                            acc.unsup = acc.unsup || o.unsup;
                            ++count;
                            continue;
                        }
                        if (mode != 0)
                        {
                            fail("Invalid set operation in character class");
                            return false;
                        }
                        Opnd o;
                        bool single;
                        std::uint32_t cp = 0;
                        if (!class_operand(o, single, cp))
                            return false;
                        if (i_ < n_ && p_[i_] == '-' && !at(i_ + 1, '-'))
                        {
                            if (!single)
                            {
                                fail(i_ + 1 >= n_ ? "Unterminated character class" : "Invalid character class");
                                return false;
                            }
                            ++i_;
                            Opnd o2;
                            bool single2;
                            std::uint32_t cp2 = 0;
                            if (!class_operand(o2, single2, cp2))
                                return false;
                            if (!single2)
                            {
                                fail("Invalid character class");
                                return false;
                            }
                            if (cp > cp2)
                            {
                                fail("Range out of order in character class");
                                return false;
                            }
                            CharSet rs;
                            rs.add(cp, cp2);
                            o.set = icase_ ? equiv(true).fold(rs) : rs;
                            range_seen = true;
                            if (i_ < n_ && p_[i_] == '-' && !at(i_ + 1, '-'))
                            {
                                fail("Invalid character class");
                                return false;
                            }
                        }
                        else if (single)
                            o.set.add(fold_cp(cp), fold_cp(cp));
                        o.set.norm();
                        acc.set.add(o.set);
                        acc.set.norm();
                        for (std::size_t k = 0; k < o.strs.size(); ++k)
                            if (!strings_has(acc.strs, o.strs[k]))
                                acc.strs.push_back(o.strs[k]);
                        acc.mcs = acc.mcs || o.mcs;
                        acc.unsup = acc.unsup || o.unsup;
                        ++count;
                    }
                    acc.set.norm();
                    if (neg)
                    {
                        if (acc.mcs)
                        {
                            fail("Negated character class may contain strings");
                            return false;
                        }
                        acc.set = icase_ ? CharSet::subtract(acc.set.complement(), equiv(true).domain()) : acc.set.complement();
                    }
                    out = static_cast<Opnd &&>(acc);
                    return true;
                }

                int parse_class_v()
                {
                    Opnd o;
                    if (!class_v(o))
                        return -1;
                    return class_node(o);
                }

                void load_strings(Opnd &o)
                {
                    o.mcs = true;
                    const std::uint32_t *pool = uni::EmojiTables<>::kPool;
                    for (std::size_t k = 0; k < uni::kEmojiPoolSize;)
                    {
                        std::uint32_t h = pool[k];
                        std::size_t len = h & 0xFF;
                        if ((h >> 8) & smask_)
                        {
                            if (len == 1)
                                o.set.add(fold_cp(pool[k + 1]), fold_cp(pool[k + 1]));
                            else
                            {
                                Vector<std::uint32_t> str;
                                for (std::size_t j = 0; j < len; ++j)
                                    str.push_back(fold_cp(pool[k + 1 + j]));
                                o.strs.push_back(static_cast<Vector<std::uint32_t> &&>(str));
                            }
                        }
                        k += 1 + len;
                    }
                    o.set.norm();
                }

                struct Trie
                {
                    Vector<std::uint32_t> keys;
                    Vector<int> kids;
                    bool term;
                    Trie() : term(false) {}
                };

                int trie_node(const Vector<Trie> &t, int ti, int depth)
                {
                    if (depth > kMaxDepth)
                    {
                        fail("Regular expression too complex");
                        return -1;
                    }
                    const Trie &n = t[static_cast<std::size_t>(ti)];
                    Vector<int> alts;
                    for (std::size_t k = 0; k < n.kids.size(); ++k)
                    {
                        Vector<int> seq;
                        seq.push_back(leaf(N_Char, static_cast<std::int32_t>(n.keys[k])));
                        int cur = n.kids[k];
                        while (t[static_cast<std::size_t>(cur)].kids.size() == 1 && !t[static_cast<std::size_t>(cur)].term)
                        {
                            const Trie &c = t[static_cast<std::size_t>(cur)];
                            seq.push_back(leaf(N_Char, static_cast<std::int32_t>(c.keys[0])));
                            cur = c.kids[0];
                        }
                        if (!t[static_cast<std::size_t>(cur)].kids.empty())
                        {
                            int sub = trie_node(t, cur, depth + 1);
                            if (sub < 0)
                                return -1;
                            seq.push_back(sub);
                        }
                        alts.push_back(seq.size() == 1 ? seq[0] : make_list(N_Concat, seq));
                    }
                    if (n.term)
                        alts.push_back(leaf(N_Empty, 0));
                    return alts.size() == 1 ? alts[0] : make_list(N_Alt, alts);
                }

                int class_node(Opnd &o)
                {
                    CharSet set = o.set;
                    if (icase_)
                        equiv(true).closure(set);
                    if (o.strs.empty())
                        return make_class(set);
                    Vector<Trie> t;
                    t.push_back(Trie());
                    bool has_empty = false;
                    for (std::size_t k = 0; k < o.strs.size(); ++k)
                    {
                        const Vector<std::uint32_t> &str = o.strs[k];
                        if (str.empty())
                        {
                            has_empty = true;
                            continue;
                        }
                        std::size_t cur = 0;
                        for (std::size_t j = 0; j < str.size(); ++j)
                        {
                            std::size_t found = t[cur].keys.size();
                            for (std::size_t q = 0; q < t[cur].keys.size(); ++q)
                                if (t[cur].keys[q] == str[j])
                                {
                                    found = q;
                                    break;
                                }
                            if (found == t[cur].keys.size())
                            {
                                t.push_back(Trie());
                                int nid = static_cast<int>(t.size()) - 1;
                                t[cur].keys.push_back(str[j]);
                                t[cur].kids.push_back(nid);
                            }
                            cur = static_cast<std::size_t>(t[cur].kids[found]);
                        }
                        t[cur].term = true;
                    }
                    Vector<int> alts;
                    if (!t[0].kids.empty())
                    {
                        int tn = trie_node(t, 0, 0);
                        if (tn < 0)
                            return -1;
                        alts.push_back(tn);
                    }
                    if (!set.empty() || alts.empty())
                        alts.push_back(make_class(set));
                    if (has_empty)
                        alts.push_back(leaf(N_Empty, 0));
                    return alts.size() == 1 ? alts[0] : make_list(N_Alt, alts);
                }
            };

            class Compiler
            {
            public:
                Compiler(Program &prog, const Vector<Node> &nodes, unsigned flags)
                    : prog_(prog), nodes_(nodes), icase_((flags & F_IgnoreCase) != 0),
                      uni_((flags & (F_Unicode | F_UnicodeSets)) != 0), nsplits_(0)
                {
                }

                void compile(int root)
                {
                    prog_.unicode = uni_;
                    prog_.icase = icase_;
                    prog_.memo_ok = true;
                    gen(root, false);
                    emit(Op_Match, 0, 0, 0);
                    if (nsplits_ > 65535)
                        prog_.memo_ok = false;
                    prog_.nsplits = nsplits_;
                    prog_.min_len = static_cast<std::size_t>(nodes_[static_cast<std::size_t>(root)].minw);
                    prog_.anchored = anchored(root);
                    look_ahead(root);
                    find_whole();
                }

            private:
                void find_whole()
                {
                    for (std::size_t at = 0; at + 2 < prog_.code.size() && !uni_; ++at)
                    {
                        const Inst &in = prog_.code[at];
                        if (in.op != Op_SimpleRep || in.arg || (prog_.code[at + 1].arg & 1))
                            continue;
                        std::size_t to = at + 2;
                        while (prog_.code[to].op == Op_Save)
                            ++to;
                        const Inst &body = prog_.code[at + 1], &next = prog_.code[to];
                        bool whole = next.op == Op_Assert && next.x == As_Eol;
                        if (next.op <= Op_Char2 && !(next.arg & 1))
                            whole = !takes(body, next.x) && (next.op == Op_Char || !takes(body, next.y));
                        prog_.reps[static_cast<std::size_t>(in.x)].whole = whole;
                    }
                }

                bool takes(const Inst &body, std::int32_t ch) const
                {
                    const std::uint32_t c = static_cast<std::uint32_t>(ch);
                    switch (body.op)
                    {
                    case Op_Char:
                        return body.x == ch;
                    case Op_Char2:
                        return body.x == ch || body.y == ch;
                    case Op_Class:
                        return prog_.classes[static_cast<std::size_t>(body.x)].contains(c);
                    case Op_AnyNoNL:
                        return c != '\n' && c != '\r' && c != 0x2028 && c != 0x2029;
                    default:
                        return true;
                    }
                }

                void look_ahead(int root)
                {
                    const int looks = prog_.min_len < Program::kLooks ? static_cast<int>(prog_.min_len) : Program::kLooks;
                    First f[Program::kLooks];
                    if (looks == 0)
                        return;
                    may_be(root, f, 1);
                    for (int k = 0; k < looks && !f[k].any; ++k)
                    {
                        prog_.looks = k + 1;
                        prog_.may_high = static_cast<unsigned char>(prog_.may_high | (f[k].high ? 1 << k : 0));
                        bool over = f[k].high;
                        for (unsigned c = 0; c < 256; ++c)
                        {
                            if (!(f[k].bits[c >> 5] >> (c & 31) & 1u))
                                continue;
                            prog_.may[c] = static_cast<unsigned char>(prog_.may[c] | 1 << k);
                            if (c < 128)
                                prog_.nibble[k][c & 15] = static_cast<unsigned char>(prog_.nibble[k][c & 15] | 1 << (c >> 4));
                            else
                                over = true;
                        }
                        prog_.over[k] = over ? 0xFF : 0;
                    }
                }

                struct First
                {
                    std::uint32_t bits[8];
                    bool high;
                    bool any;
                    First() : high(false), any(false)
                    {
                        for (int i = 0; i < 8; ++i)
                            bits[i] = 0;
                    }
                    void add(const First &o)
                    {
                        for (int i = 0; i < 8; ++i)
                            bits[i] |= o.bits[i];
                        high = high || o.high;
                        any = any || o.any;
                    }
                    void set(std::uint32_t c)
                    {
                        if (c < 256)
                            bits[c >> 5] |= 1u << (c & 31);
                        else
                            high = true;
                    }
                };

                Program &prog_;
                const Vector<Node> &nodes_;
                bool icase_;
                bool uni_;
                std::size_t nsplits_;

                const Node &node(int n) const { return nodes_[static_cast<std::size_t>(n)]; }
                int pc() const { return static_cast<int>(prog_.code.size()); }

                int emit(std::uint8_t op, std::uint8_t arg, std::int32_t x, std::int32_t y)
                {
                    Inst in;
                    in.op = op;
                    in.arg = arg;
                    in.split = 0;
                    in.x = x;
                    in.y = y;
                    prog_.code.push_back(in);
                    return pc() - 1;
                }

                int emit_split(std::int32_t x, std::int32_t y)
                {
                    int at = emit(Op_Split, 0, x, y);
                    prog_.code[static_cast<std::size_t>(at)].split = static_cast<std::uint16_t>(nsplits_ < 65535 ? nsplits_ : 0);
                    ++nsplits_;
                    return at;
                }

                Inst &code(int at) { return prog_.code[static_cast<std::size_t>(at)]; }

                void set_split(int at, bool lazy, int body, int exit)
                {
                    code(at).x = lazy ? exit : body;
                    code(at).y = lazy ? body : exit;
                }

                bool anchored(int n) const
                {
                    const Node &nd = node(n);
                    if (nd.kind == N_Assert)
                        return nd.a == As_Bol;
                    if (nd.kind == N_Concat || nd.kind == N_Group)
                        return anchored(nd.child);
                    if (nd.kind == N_Alt)
                    {
                        for (int c = nd.child; c >= 0; c = node(c).next)
                            if (!anchored(c))
                                return false;
                        return true;
                    }
                    return false;
                }

                void gen_char(std::uint32_t cp, bool back, bool icase)
                {
                    std::uint8_t arg = back ? 1 : 0;
                    if (icase)
                    {
                        Vector<std::uint32_t> m;
                        equiv(uni_).members(cp, m);
                        if (m.size() == 2)
                        {
                            emit(Op_Char2, arg, static_cast<std::int32_t>(m[0]), static_cast<std::int32_t>(m[1]));
                            return;
                        }
                        if (m.size() > 2)
                        {
                            CharSet cs;
                            for (std::size_t i = 0; i < m.size(); ++i)
                                cs.add(m[i], m[i]);
                            cs.norm();
                            ClassSet c;
                            c.build(cs);
                            prog_.classes.push_back(static_cast<ClassSet &&>(c));
                            emit(Op_Class, arg, static_cast<std::int32_t>(prog_.classes.size()) - 1, 0);
                            return;
                        }
                    }
                    emit(Op_Char, arg, static_cast<std::int32_t>(cp), 0);
                }

                void reset_caps(const Node &child)
                {
                    if (child.ghi >= child.glo)
                        emit(Op_Reset, 0, child.glo, child.ghi);
                }

                void gen(int n, bool back)
                {
                    const Node &nd = node(n);
                    switch (nd.kind)
                    {
                    case N_Empty:
                        break;
                    case N_Char:
                        gen_char(static_cast<std::uint32_t>(nd.a), back, (nd.flag & 2) != 0);
                        break;
                    case N_Any:
                        emit((nd.flag & 4) ? Op_Any : Op_AnyNoNL, back ? 1 : 0, 0, 0);
                        break;
                    case N_Class:
                        emit(Op_Class, back ? 1 : 0, nd.a, 0);
                        break;
                    case N_Concat:
                    {
                        Vector<int> items;
                        for (int c = nd.child; c >= 0; c = node(c).next)
                            items.push_back(c);
                        if (back)
                            for (std::size_t i = items.size(); i-- > 0;)
                                gen(items[i], true);
                        else
                            for (std::size_t i = 0; i < items.size(); ++i)
                                gen(items[i], false);
                        break;
                    }
                    case N_Alt:
                    {
                        Vector<int> jumps;
                        for (int c = nd.child; c >= 0; c = node(c).next)
                        {
                            if (node(c).next >= 0)
                            {
                                int sp = emit_split(0, 0);
                                code(sp).x = sp + 1;
                                gen(c, back);
                                jumps.push_back(emit(Op_Jmp, 0, 0, 0));
                                code(sp).y = pc();
                            }
                            else
                                gen(c, back);
                        }
                        for (std::size_t i = 0; i < jumps.size(); ++i)
                            code(jumps[i]).x = pc();
                        break;
                    }
                    case N_Group:
                        emit(Op_Save, 0, back ? nd.a * 2 + 1 : nd.a * 2, 0);
                        gen(nd.child, back);
                        emit(Op_Save, 0, back ? nd.a * 2 : nd.a * 2 + 1, 0);
                        break;
                    case N_Backref:
                        prog_.memo_ok = false;
                        emit(Op_Backref, static_cast<std::uint8_t>((back ? 1 : 0) | ((nd.flag & 2) ? 2 : 0)), nd.a, nd.b);
                        break;
                    case N_Assert:
                        emit(Op_Assert, 0, (uni_ && (nd.flag & 2) && (nd.a == As_WordB || nd.a == As_NotWordB)) ? nd.a + 2 : nd.a, 0);
                        break;
                    case N_Look:
                    {
                        prog_.memo_ok = false;
                        std::uint8_t neg = nd.a & 1;
                        int ls = emit(Op_LookStart, neg, 0, 0);
                        gen(nd.child, nd.a >= 2);
                        emit(Op_LookEnd, neg, 0, 0);
                        code(ls).x = pc();
                        break;
                    }
                    case N_Repeat:
                        gen_repeat(nd, back);
                        break;
                    }
                }

                void gen_repeat(const Node &r, bool back)
                {
                    std::int32_t min = r.a, max = r.b;
                    bool lazy = (r.flag & 1) != 0;
                    if (max == 0)
                        return;
                    const Node &ch = node(r.child);
                    if (min == 1 && max == 1)
                    {
                        gen(r.child, back);
                        return;
                    }
                    if (!back && (ch.kind == N_Char || ch.kind == N_Any || ch.kind == N_Class))
                    {
                        RepInfo ri;
                        ri.min = min;
                        ri.max = max;
                        ri.glo = 0;
                        ri.ghi = -1;
                        ri.lazy = lazy;
                        prog_.reps.push_back(ri);
                        emit(Op_SimpleRep, lazy ? 1 : 0, static_cast<std::int32_t>(prog_.reps.size()) - 1, 0);
                        gen(r.child, false);
                        return;
                    }
                    std::int64_t copies = static_cast<std::int64_t>(min) + (max < 0 ? 1 : max - min);
                    if (ch.minw >= 1 && copies * ch.sz <= 3000)
                    {
                        if (min == 1 && max < 0)
                        {
                            int top = pc();
                            reset_caps(ch);
                            gen(r.child, back);
                            int sp = emit_split(0, 0);
                            set_split(sp, lazy, top, sp + 1);
                            return;
                        }
                        for (std::int32_t i = 0; i < min; ++i)
                        {
                            reset_caps(ch);
                            gen(r.child, back);
                        }
                        if (max < 0)
                        {
                            int top = pc();
                            int sp = emit_split(0, 0);
                            reset_caps(ch);
                            gen(r.child, back);
                            emit(Op_Jmp, 0, top, 0);
                            set_split(sp, lazy, sp + 1, pc());
                            return;
                        }
                        Vector<int> splits;
                        for (std::int32_t i = min; i < max; ++i)
                        {
                            int sp = emit_split(0, 0);
                            splits.push_back(sp);
                            reset_caps(ch);
                            gen(r.child, back);
                        }
                        for (std::size_t i = 0; i < splits.size(); ++i)
                            set_split(splits[i], lazy, splits[i] + 1, pc());
                        return;
                    }
                    prog_.memo_ok = false;
                    RepInfo ri;
                    ri.min = min;
                    ri.max = max;
                    ri.glo = ch.glo;
                    ri.ghi = ch.ghi;
                    ri.lazy = lazy;
                    prog_.reps.push_back(ri);
                    std::int32_t idx = static_cast<std::int32_t>(prog_.reps.size()) - 1;
                    emit(Op_RepInit, 0, idx, 0);
                    int top = pc();
                    int enter = emit(Op_RepEnter, 0, idx, 0);
                    emit(Op_RepBegin, 0, idx, 0);
                    gen(r.child, back);
                    emit(Op_RepNext, 0, idx, top);
                    code(enter).y = pc();
                }

                /* Into f[k], what may be k places after the beginning of a match, for the part of it at node n, when that part begins at
                ** one of the places `at` (bit k: k places on, the last bit: beyond those looked at). Where it ends, the same way. */
                unsigned may_be(int n, First *f, unsigned at) const
                {
                    constexpr unsigned beyond = 1u << Program::kLooks;
                    if (at == beyond)
                        return at;
                    const Node &nd = node(n);
                    switch (nd.kind)
                    {
                    case N_Char:
                    case N_Any:
                    case N_Class:
                    {
                        First c;
                        if (nd.kind == N_Any)
                            c.any = true;
                        else if (nd.kind == N_Char)
                        {
                            if (nd.flag & 2)
                            {
                                Vector<std::uint32_t> m;
                                equiv(uni_).members(static_cast<std::uint32_t>(nd.a), m);
                                for (std::size_t i = 0; i < m.size(); ++i)
                                    c.set(m[i]);
                            }
                            c.set(static_cast<std::uint32_t>(nd.a));
                        }
                        else
                        {
                            const ClassSet &set = prog_.classes[static_cast<std::size_t>(nd.a)];
                            for (int i = 0; i < 8; ++i)
                                c.bits[i] = set.bits[i];
                            c.high = !set.ranges.empty();
                        }
                        for (int k = 0; k < Program::kLooks; ++k)
                            if (at >> k & 1)
                                f[k].add(c);
                        return (at << 1 & (2 * beyond - 1)) | (at & beyond);
                    }
                    case N_Concat:
                        for (int c = nd.child; c >= 0; c = node(c).next)
                            at = may_be(c, f, at);
                        return at;
                    case N_Alt:
                    {
                        unsigned end = 0;
                        for (int c = nd.child; c >= 0; c = node(c).next)
                            end |= may_be(c, f, at);
                        return end;
                    }
                    case N_Repeat:
                    {
                        unsigned end = 0;
                        for (std::int32_t i = 0;; ++i)
                        {
                            if (i >= nd.a)
                                end |= at;
                            if (i == nd.b)
                                return end;
                            const unsigned next = may_be(nd.child, f, at);
                            if (next == at) /* (no further turn goes anywhere else) */
                                return end | at;
                            at = next;
                        }
                    }
                    case N_Group:
                        return may_be(nd.child, f, at);
                    case N_Backref: /* (any text, none too) */
                        for (int k = 0; k < Program::kLooks; ++k)
                            if (at & ((2u << k) - 1))
                                f[k].any = true;
                        return (2 * beyond - 1) & ~((at & (0u - at)) - 1);
                    default:
                        return at;
                    }
                }
            };

            enum FrameKind : std::uint32_t
            {
                Fr_Alt,
                Fr_UndoCap,
                Fr_UndoCnt,
                Fr_UndoStart,
                Fr_LookPos,
                Fr_LookNeg,
                Fr_Back,
                Fr_Lazy
            };

            struct Frame
            {
                std::uint32_t kind;
                std::int32_t pc;
                std::uint32_t pos;
                std::uint32_t val;
                Frame() = default;
                Frame(std::uint32_t k, std::int32_t c, std::uint32_t p, std::uint32_t v) noexcept : kind(k), pc(c), pos(p), val(v) {}
            };

            struct RunnerScratch
            {
                Vector<std::uint32_t> caps;
                Vector<std::uint32_t> cnt;
                Vector<std::uint32_t> start;
                Vector<Frame> stack;
                bool busy = false;
            };

            inline RunnerScratch &shared_runner_scratch()
            {
                static thread_local RunnerScratch sc;
                return sc;
            }

            /* n times v, in the room it has: the same pattern comes again and again with the same counts */
            template <typename T>
            inline void refill(Vector<T> &v, std::size_t n, T x)
            {
                if (v.size() != n)
                {
                    v.clear();
                    v.resize(n, x);
                    return;
                }
                T *p = v.data();
                for (std::size_t k = 0; k < n; ++k)
                {
                    p[k] = x;
#if defined(__GNUC__)
                    __asm__("" : "+r"(k)); /* (a handful: not worth the call the compiler would make of it) */
#endif
                }
            }

            template <typename Unit>
            class Runner
            {
            public:
                static constexpr std::size_t kMaxMemoBits = std::size_t(1) << 28;
                static constexpr bool kWide = sizeof(Unit) > 1;

                Runner(const Program &prog, const Unit *s, std::size_t n, std::size_t max_steps, std::size_t max_stack)
                    : prog_(prog), s_(s), n_(static_cast<std::uint32_t>(n)), unicode_(prog.unicode && kWide),
                      steps_(0), max_steps_(max_steps), max_stack_(max_stack),
                      memo_ready_(false), memo_on_(false), stride_(n + 1), threshold_(0), sc_(pick_scratch(own_)),
                      caps_(sc_->caps), cnt_(sc_->cnt), start_(sc_->start), stack_(sc_->stack)
                {
                    if (caps_.size() != (prog.ngroups + 1) * 2) /* (run fills them) */
                        refill<std::uint32_t>(caps_, (prog.ngroups + 1) * 2, kNone);
                    refill<std::uint32_t>(cnt_, prog.reps.size(), 0);
                    refill<std::uint32_t>(start_, prog.reps.size(), kNone);
                    if (stack_.capacity() < 64)
                        stack_.reserve(64);
                    if (prog.memo_ok && prog.nsplits > 0)
                    {
                        std::size_t bits = prog.nsplits * stride_;
                        memo_ready_ = bits / stride_ == prog.nsplits && bits <= kMaxMemoBits;
                        threshold_ = 64 + bits / 512;
                    }
                }

                ~Runner()
                {
                    if (sc_ != &own_)
                    {
                        if (sc_->stack.capacity() > 65536)
                            Vector<Frame>().swap(sc_->stack);
                        sc_->busy = false;
                    }
                }

                Runner(const Runner &) = delete;
                Runner &operator=(const Runner &) = delete;

                const Vector<std::uint32_t> &caps() const noexcept { return caps_; }

                /* a letter in one case (Op_Char) or in both (Op_Char2), read forward and a unit long */
                bool letter(const Inst &in) const noexcept { return in.op <= Op_Char2 && !(in.arg & 1) && !(kWide && unicode_); }

                static bool is_letter(const Inst &in, std::uint32_t c) noexcept
                {
                    return c == static_cast<std::uint32_t>(in.x) || (in.op == Op_Char2 && c == static_cast<std::uint32_t>(in.y));
                }

                /* pos is the end of the subject (hit_end: see JsCaptures::hit_end) */
                bool at_end(std::uint32_t pos) const noexcept
                {
                    if (pos < n_)
                        return false;
                    hit_end_ = true;
                    return true;
                }
                bool hit_end() const noexcept { return hit_end_; }

                bool refuses(const Inst &in, std::uint32_t pos) const { return letter(in) && (at_end(pos) || !is_letter(in, s_[pos])); }

                /* the character that has to come where the code at pc goes on, after the marks of groups, or null: any may */
                const Inst *must_be(std::int32_t pc) const
                {
                    const Inst *in = prog_.code.data() + pc;
                    while (in->op == Op_Save)
                        ++in;
                    return letter(*in) ? in : nullptr;
                }

                /* a lazy repetition at p, after c turns: on to where what follows it can begin. false: nowhere */
                bool lazy_on(const Inst &body, const RepInfo &ri, const Inst *next, std::uint32_t &p, std::uint32_t &c)
                {
                    if (!next || (body.arg & 1))
                        return true;
                    while (refuses(*next, p))
                    {
                        if ((ri.max >= 0 && c >= static_cast<std::uint32_t>(ri.max)) || !take(body, p))
                            return false;
                        ++c;
                        ++steps_;
                    }
                    return true;
                }

                int run(std::size_t start)
                {
                    stack_.clear();
                    refill<std::uint32_t>(caps_, caps_.size(), kNone);
                    const Inst *code = prog_.code.data();
                    std::int32_t pc = 0;
                    std::uint32_t pos = static_cast<std::uint32_t>(start);
                    caps_[0] = pos;
                    for (;;)
                    {
                        const Inst &in = code[pc];
                        switch (in.op)
                        {
                        case Op_Char:
                        case Op_Char2:
                            if (letter(in)) /* forward, a unit a character: nearly all there is */
                            {
                                if (refuses(in, pos))
                                    break;
                                ++pos;
                                ++pc;
                                for (; letter(code[pc]) && !at_end(pos) && is_letter(code[pc], s_[pos]); ++pc)
                                    ++pos; /* (a word: no way back to the switch for each letter) */
                                continue;
                            }
                            if (take(in, pos))
                            {
                                ++pc;
                                continue;
                            }
                            break;
                        case Op_Class:
                            if (!(in.arg & 1) && !(kWide && unicode_))
                            {
                                if (!at_end(pos) && prog_.classes[static_cast<std::size_t>(in.x)].contains(s_[pos]))
                                {
                                    ++pos;
                                    ++pc;
                                    continue;
                                }
                                break;
                            }
                            if (take(in, pos))
                            {
                                ++pc;
                                continue;
                            }
                            break;
                        case Op_Any:
                        case Op_AnyNoNL:
                            if (take(in, pos))
                            {
                                ++pc;
                                continue;
                            }
                            break;
                        case Op_Split:
                            if (++steps_ > max_steps_ || stack_.size() >= max_stack_)
                                return 2;
                            if (!memo_on_ && memo_ready_ && steps_ > threshold_)
                                enable_memo();
                            if (memo_on_)
                            {
                                std::size_t bit = static_cast<std::size_t>(in.split) * stride_ + pos;
                                std::size_t w = bit >> 6;
                                std::uint64_t mask = std::uint64_t(1) << (bit & 63);
                                if (memo_[w] & mask)
                                    break;
                                memo_[w] |= mask;
                            }
                            /* a way that begins with a character that is not here is no way: nothing to come back to */
                            if (refuses(code[in.x], pos))
                            {
                                pc = in.y;
                                continue;
                            }
                            if (refuses(code[in.y], pos))
                            {
                                pc = in.x;
                                continue;
                            }
                            push(Fr_Alt, in.y, pos, 0);
                            pc = in.x;
                            continue;
                        case Op_Jmp:
                            pc = in.x;
                            continue;
                        case Op_Save:
                            if (!stack_.empty()) /* with no choice to go back to, a failure is the end of this start */
                                push(Fr_UndoCap, in.x, 0, caps_[static_cast<std::size_t>(in.x)]);
                            caps_[static_cast<std::size_t>(in.x)] = pos;
                            ++pc;
                            continue;
                        case Op_Match:
                            caps_[1] = pos;
                            return 1;
                        case Op_Assert:
                            if (check_assert(in.x, pos))
                            {
                                ++pc;
                                continue;
                            }
                            break;
                        case Op_Backref:
                            if (backref(in, pos))
                            {
                                ++pc;
                                continue;
                            }
                            break;
                        case Op_Reset:
                            reset_caps(in.x, in.y);
                            ++pc;
                            continue;
                        case Op_SimpleRep:
                        {
                            const RepInfo &ri = prog_.reps[static_cast<std::size_t>(in.x)];
                            const Inst &body = code[pc + 1];
                            std::uint32_t p = pos, c = 0;
                            bool ok = true;
                            for (; c < static_cast<std::uint32_t>(ri.min); ++c)
                                if (!take(body, p))
                                {
                                    ok = false;
                                    break;
                                }
                            if (!ok)
                                break;
                            if (in.arg)
                            {
                                if (!lazy_on(body, ri, must_be(pc + 2), p, c))
                                    break;
                                if (steps_ > max_steps_)
                                    return 2;
                                if (ri.max < 0 || c < static_cast<std::uint32_t>(ri.max))
                                {
                                    if (stack_.size() >= max_stack_)
                                        return 2;
                                    push(Fr_Lazy, pc, p, c);
                                }
                            }
                            else
                            {
                                std::uint32_t minpos = p;
                                if (!(body.arg & 1) && !(kWide && unicode_))
                                {
                                    std::uint32_t room = n_ - p;
                                    if (ri.max >= 0 && static_cast<std::uint32_t>(ri.max) - c < room)
                                        room = static_cast<std::uint32_t>(ri.max) - c;
                                    p = skip_while(body, p, p + room);
                                    at_end(p);
                                    c += p - minpos;
                                }
                                else
                                {
                                    while ((ri.max < 0 || c < static_cast<std::uint32_t>(ri.max)) && take(body, p))
                                        ++c;
                                }
                                steps_ += c;
                                if (steps_ > max_steps_)
                                    return 2;
                                if (ri.whole && !(kWide && unicode_))
                                {
                                    const Inst *next = must_be(pc + 2);
                                    if (next ? refuses(*next, p) : !at_end(p))
                                        break;
                                }
                                else if (p > minpos)
                                {
                                    if (stack_.size() >= max_stack_)
                                        return 2;
                                    push(Fr_Back, pc + 2, p, minpos);
                                }
                            }
                            pos = p;
                            pc += 2;
                            continue;
                        }
                        case Op_RepInit:
                            push(Fr_UndoCnt, in.x, 0, cnt_[static_cast<std::size_t>(in.x)]);
                            cnt_[static_cast<std::size_t>(in.x)] = 0;
                            ++pc;
                            continue;
                        case Op_RepEnter:
                        {
                            const RepInfo &ri = prog_.reps[static_cast<std::size_t>(in.x)];
                            std::uint32_t c = cnt_[static_cast<std::size_t>(in.x)];
                            if (++steps_ > max_steps_ || stack_.size() >= max_stack_)
                                return 2;
                            if (ri.max >= 0 && c >= static_cast<std::uint32_t>(ri.max))
                            {
                                pc = in.y;
                                continue;
                            }
                            if (c < static_cast<std::uint32_t>(ri.min))
                            {
                                ++pc;
                                continue;
                            }
                            if (ri.lazy)
                            {
                                push(Fr_Alt, pc + 1, pos, 0);
                                pc = in.y;
                            }
                            else
                            {
                                push(Fr_Alt, in.y, pos, 0);
                                ++pc;
                            }
                            continue;
                        }
                        case Op_RepBegin:
                        {
                            const RepInfo &ri = prog_.reps[static_cast<std::size_t>(in.x)];
                            push(Fr_UndoStart, in.x, 0, start_[static_cast<std::size_t>(in.x)]);
                            start_[static_cast<std::size_t>(in.x)] = pos;
                            if (ri.ghi >= ri.glo)
                                reset_caps(ri.glo, ri.ghi);
                            ++pc;
                            continue;
                        }
                        case Op_RepNext:
                        {
                            const RepInfo &ri = prog_.reps[static_cast<std::size_t>(in.x)];
                            std::uint32_t c = cnt_[static_cast<std::size_t>(in.x)];
                            if (c >= static_cast<std::uint32_t>(ri.min) && pos == start_[static_cast<std::size_t>(in.x)])
                                break;
                            push(Fr_UndoCnt, in.x, 0, c);
                            cnt_[static_cast<std::size_t>(in.x)] = c + 1;
                            pc = in.y;
                            continue;
                        }
                        case Op_LookStart:
                            if (stack_.size() >= max_stack_)
                                return 2;
                            push(in.arg ? Fr_LookNeg : Fr_LookPos, in.x, pos, 0);
                            ++pc;
                            continue;
                        case Op_LookEnd:
                            if (in.arg)
                            {
                                unwind_neg();
                                break;
                            }
                            pos = commit_look();
                            ++pc;
                            continue;
                        }
                        int r = backtrack(pc, pos);
                        if (r != 1)
                            return r == 0 ? 0 : 2;
                    }
                }

            private:
                const Program &prog_;
                const Unit *s_;
                std::uint32_t n_;
                mutable bool hit_end_ = false;
                bool unicode_;
                std::size_t steps_;
                std::size_t max_steps_;
                std::size_t max_stack_;
                bool memo_ready_;
                bool memo_on_;
                std::size_t stride_;
                std::size_t threshold_;
                RunnerScratch own_;
                RunnerScratch *sc_;
                Vector<std::uint32_t> &caps_;
                Vector<std::uint32_t> &cnt_;
                Vector<std::uint32_t> &start_;
                Vector<Frame> &stack_;
                Vector<std::uint64_t> memo_;

                static RunnerScratch *pick_scratch(RunnerScratch &fallback)
                {
                    RunnerScratch &sh = shared_runner_scratch();
                    if (sh.busy)
                        return &fallback;
                    sh.busy = true;
                    return &sh;
                }

                void enable_memo()
                {
                    memo_.resize(((prog_.nsplits * stride_) + 63) / 64, 0);
                    memo_on_ = true;
                }

                void push(std::uint32_t kind, std::int32_t pc, std::uint32_t pos, std::uint32_t val)
                {
                    stack_.emplace_back(kind, pc, pos, val); // (in place: copying a Frame just written field by field stalls on the store)
                }

                void reset_caps(std::int32_t glo, std::int32_t ghi)
                {
                    for (std::size_t k = static_cast<std::size_t>(glo) * 2; k < (static_cast<std::size_t>(ghi) + 1) * 2; ++k)
                        if (caps_[k] != kNone)
                        {
                            push(Fr_UndoCap, static_cast<std::int32_t>(k), 0, caps_[k]);
                            caps_[k] = kNone;
                        }
                }

                static bool is_high(std::uint32_t c) noexcept { return c >= 0xD800 && c <= 0xDBFF; }
                static bool is_low(std::uint32_t c) noexcept { return c >= 0xDC00 && c <= 0xDFFF; }

                std::uint32_t rd_fwd(std::uint32_t pos, std::uint32_t &cp) const noexcept
                {
                    if (at_end(pos))
                        return 0;
                    std::uint32_t c = s_[pos];
                    if (kWide && unicode_ && is_high(c) && !at_end(pos + 1) && is_low(s_[pos + 1]))
                    {
                        cp = 0x10000 + ((c - 0xD800) << 10) + (s_[pos + 1] - 0xDC00);
                        return 2;
                    }
                    cp = c;
                    return 1;
                }

                std::uint32_t rd_bwd(std::uint32_t pos, std::uint32_t &cp) const noexcept
                {
                    if (pos == 0)
                        return 0;
                    std::uint32_t c = s_[pos - 1];
                    if (kWide && unicode_ && is_low(c) && pos >= 2 && is_high(s_[pos - 2]))
                    {
                        cp = 0x10000 + ((static_cast<std::uint32_t>(s_[pos - 2]) - 0xD800) << 10) + (c - 0xDC00);
                        return 2;
                    }
                    cp = c;
                    return 1;
                }

                bool test(const Inst &in, std::uint32_t cp) const noexcept
                {
                    switch (in.op)
                    {
                    case Op_Char:
                        return cp == static_cast<std::uint32_t>(in.x);
                    case Op_Char2:
                        return cp == static_cast<std::uint32_t>(in.x) || cp == static_cast<std::uint32_t>(in.y);
                    case Op_Class:
                        return prog_.classes[static_cast<std::size_t>(in.x)].contains(cp);
                    case Op_Any:
                        return true;
                    default:
                        return !is_line_term(cp);
                    }
                }

                /* a greedy run of one unit each, forward: what the body takes is decided once, not per character. As the skip
                ** bytecodes of V8's regexp interpreter (regexp-interpreter.cc, SKIP_UNTIL_BIT_IN_TABLE and its family) */
                std::uint32_t skip_while(const Inst &in, std::uint32_t p, std::uint32_t end) const noexcept
                {
                    const Unit *const s = s_;
                    switch (in.op)
                    {
                    case Op_Class:
                    {
                        const ClassSet &cs = prog_.classes[static_cast<std::size_t>(in.x)];
                        const std::uint32_t *const bits = cs.bits;
                        for (; p < end; ++p)
                        {
                            const std::uint32_t cp = s[p];
                            if (kWide && cp >= 256)
                            {
                                if (!cs.contains(cp))
                                    break;
                            }
                            else if (!((bits[cp >> 5] >> (cp & 31)) & 1u))
                                break;
                        }
                        return p;
                    }
                    case Op_Any:
                        return end;
                    default:
                        while (p < end && test(in, s[p]))
                            ++p;
                        return p;
                    }
                }

                bool take(const Inst &in, std::uint32_t &pos) const noexcept
                {
                    std::uint32_t cp;
                    if (in.arg & 1)
                    {
                        std::uint32_t len = rd_bwd(pos, cp);
                        if (!len || !test(in, cp))
                            return false;
                        pos -= len;
                        return true;
                    }
                    std::uint32_t len = rd_fwd(pos, cp);
                    if (!len || !test(in, cp))
                        return false;
                    pos += len;
                    return true;
                }

                static bool word(std::uint32_t c, bool x) noexcept
                {
                    return c < 128 ? is_ascii_word(c) : (x && (c == 0x17F || c == 0x212A));
                }

                bool check_assert(std::int32_t kind, std::uint32_t pos) const noexcept
                {
                    switch (kind)
                    {
                    case As_Bol:
                        return pos == 0;
                    case As_BolMulti:
                        return pos == 0 || is_line_term(s_[pos - 1]);
                    case As_Eol:
                        return at_end(pos);
                    case As_EolMulti:
                        return at_end(pos) || is_line_term(s_[pos]);
                    default:
                    {
                        bool x = kind >= As_WordBX;
                        bool a = pos > 0 && word(s_[pos - 1], x);
                        bool b = !at_end(pos) && word(s_[pos], x);
                        return (a != b) == ((kind & 1) == (As_WordB & 1));
                    }
                    }
                }

                bool backref(const Inst &in, std::uint32_t &pos) const noexcept
                {
                    std::size_t group = static_cast<std::size_t>(in.x);
                    if (in.y)
                        for (std::size_t g = 1; g < prog_.names.size(); ++g)
                            if (StringView(prog_.names[g]) == StringView(prog_.names[group]) && caps_[g * 2] != kNone && caps_[g * 2 + 1] != kNone)
                            {
                                group = g;
                                break;
                            }
                    std::uint32_t a = caps_[group * 2];
                    std::uint32_t b = caps_[group * 2 + 1];
                    if (a == kNone || b == kNone)
                        return true;
                    std::uint32_t len = b - a;
                    bool back = (in.arg & 1) != 0;
                    if (back ? pos < len : (static_cast<std::uint64_t>(pos) + len > n_ && (hit_end_ = true)))
                        return false;
                    std::uint32_t from = back ? pos - len : pos;
                    if (in.arg & 2)
                    {
                        std::uint32_t i = 0;
                        while (i < len)
                        {
                            std::uint32_t c1 = 0, c2 = 0;
                            std::uint32_t l1 = rd_fwd(a + i, c1);
                            std::uint32_t l2 = rd_fwd(from + i, c2);
                            if (l1 != l2 || canon(c1, prog_.unicode) != canon(c2, prog_.unicode))
                                return false;
                            i += l1;
                        }
                    }
                    else
                        for (std::uint32_t i = 0; i < len; ++i)
                            if (s_[a + i] != s_[from + i])
                                return false;
                    pos = back ? from : pos + len;
                    return true;
                }

                void unwind_neg()
                {
                    while (!stack_.empty())
                    {
                        Frame &f = stack_.back();
                        switch (f.kind)
                        {
                        case Fr_UndoCap:
                            caps_[static_cast<std::size_t>(f.pc)] = f.val;
                            break;
                        case Fr_UndoCnt:
                            cnt_[static_cast<std::size_t>(f.pc)] = f.val;
                            break;
                        case Fr_UndoStart:
                            start_[static_cast<std::size_t>(f.pc)] = f.val;
                            break;
                        case Fr_LookNeg:
                            stack_.pop_back();
                            return;
                        default:
                            break;
                        }
                        stack_.pop_back();
                    }
                }

                std::uint32_t commit_look()
                {
                    std::size_t m = stack_.size();
                    while (m > 0 && stack_[m - 1].kind != Fr_LookPos)
                        --m;
                    std::size_t mark = m - 1;
                    std::uint32_t pos = stack_[mark].pos;
                    std::size_t w = mark;
                    for (std::size_t i = mark + 1; i < stack_.size(); ++i)
                    {
                        std::uint32_t k = stack_[i].kind;
                        if (k == Fr_UndoCap || k == Fr_UndoCnt || k == Fr_UndoStart)
                            stack_[w++] = stack_[i];
                    }
                    stack_.resize(w);
                    return pos;
                }

                int backtrack(std::int32_t &pc, std::uint32_t &pos)
                {
                    const Inst *code = prog_.code.data();
                    for (;;)
                    {
                        if (stack_.empty())
                            return 0;
                        Frame &f = stack_.back();
                        switch (f.kind)
                        {
                        case Fr_UndoCap:
                            caps_[static_cast<std::size_t>(f.pc)] = f.val;
                            stack_.pop_back();
                            continue;
                        case Fr_UndoCnt:
                            cnt_[static_cast<std::size_t>(f.pc)] = f.val;
                            stack_.pop_back();
                            continue;
                        case Fr_UndoStart:
                            start_[static_cast<std::size_t>(f.pc)] = f.val;
                            stack_.pop_back();
                            continue;
                        case Fr_LookPos:
                            stack_.pop_back();
                            continue;
                        case Fr_Alt:
                        case Fr_LookNeg:
                            if (++steps_ > max_steps_)
                                return 2;
                            pc = f.pc;
                            pos = f.pos;
                            stack_.pop_back();
                            return 1;
                        case Fr_Back:
                        {
                            if (++steps_ > max_steps_)
                                return 2;
                            std::uint32_t cp;
                            std::uint32_t p = f.pos - rd_bwd(f.pos, cp);
                            if (const Inst *const next = p > f.val && refuses(code[f.pc], p) ? must_be(f.pc) : nullptr)
                                while (p > f.val && refuses(*next, p)) /* back to where what follows can begin */
                                {
                                    --p;
                                    ++steps_;
                                }
                            pc = f.pc;
                            pos = p;
                            if (p > f.val)
                                f.pos = p;
                            else
                                stack_.pop_back();
                            return 1;
                        }
                        default:
                        {
                            if (++steps_ > max_steps_)
                                return 2;
                            const Inst &rep = code[f.pc];
                            const RepInfo &ri = prog_.reps[static_cast<std::size_t>(rep.x)];
                            std::uint32_t p = f.pos;
                            if (!take(code[f.pc + 1], p))
                            {
                                stack_.pop_back();
                                continue;
                            }
                            ++f.val;
                            if (!lazy_on(code[f.pc + 1], ri, must_be(f.pc + 2), p, f.val))
                            {
                                stack_.pop_back();
                                continue;
                            }
                            pc = f.pc + 2;
                            pos = p;
                            f.pos = p;
                            if (ri.max >= 0 && f.val >= static_cast<std::uint32_t>(ri.max))
                                stack_.pop_back();
                            return 1;
                        }
                        }
                    }
                }
            };
        }
    }

    struct JsCaptures
    {
        enum : std::size_t
        {
            npos = static_cast<std::size_t>(-1)
        };

        Vector<std::size_t> spans;
        /* the run looked at the end of the subject (a read, $, \b, a search to the end): with a subject cut short the
        ** answer may differ from the whole one's (Java's Matcher.hitEnd). Set by exec, false when it never did */
        bool hit_end = false;

        std::size_t groups() const noexcept { return spans.empty() ? 0 : spans.size() / 2 - 1; }
        bool matched(std::size_t g = 0) const { return spans[2 * g] != npos; }
        std::size_t start(std::size_t g = 0) const { return spans[2 * g]; }
        std::size_t end(std::size_t g = 0) const { return spans[2 * g + 1]; }
    };

    class JsRegex
    {
    public:
        enum : unsigned
        {
            Global = detail::jsre::F_Global,
            IgnoreCase = detail::jsre::F_IgnoreCase,
            Multiline = detail::jsre::F_Multiline,
            DotAll = detail::jsre::F_DotAll,
            Unicode = detail::jsre::F_Unicode,
            UnicodeSets = detail::jsre::F_UnicodeSets,
            Sticky = detail::jsre::F_Sticky,
            HasIndices = detail::jsre::F_HasIndices
        };

        enum ExecResult
        {
            NoMatch = 0,
            Matched = 1,
            TooComplex = 2
        };

        struct Error
        {
            const char *message;
            std::size_t offset;

            Error() noexcept : message(nullptr), offset(0) {}
            explicit operator bool() const noexcept { return message != nullptr; }
        };

        struct Limits
        {
            std::size_t max_steps;
            std::size_t max_stack;

            Limits() noexcept : max_steps(std::size_t(1) << 30), max_stack(std::size_t(1) << 24) {}
        };

        JsRegex() noexcept : flags_(0), valid_(false) {}

        static JsRegex compile(const char16_t *pat, std::size_t n, unsigned flags, Error *err = nullptr);
        static JsRegex compile(StringView pattern, unsigned flags, Error *err = nullptr);

        bool valid() const noexcept { return valid_; }
        explicit operator bool() const noexcept { return valid_; }
        unsigned flags() const noexcept { return flags_; }
        const Vector<char16_t> &source() const noexcept { return source_; }
        std::size_t group_count() const noexcept { return prog_.ngroups; }

        StringView group_name(std::size_t g) const
        {
            if (g >= prog_.names.size())
                detail::fatal("ct::JsRegex::group_name: grupo invalido");
            return StringView(prog_.names[g]);
        }

        int group_index(StringView name) const noexcept
        {
            for (std::size_t g = 1; g < prog_.names.size(); ++g)
                if (StringView(prog_.names[g]) == name)
                    return static_cast<int>(g);
            return -1;
        }

        bool has_named_groups() const noexcept
        {
            for (std::size_t g = 1; g < prog_.names.size(); ++g)
                if (prog_.names[g].size() != 0)
                    return true;
            return false;
        }

        /* the first place from pos on where a match may begin, as far as its first characters tell (a place past n: n) */
        template <typename Unit>
        std::size_t next_start(const Unit *s, std::size_t pos, std::size_t n) const noexcept
        {
            return prog_.looks ? prog_.next_start(s, pos, n) : pos < n ? pos : n;
        }

        const detail::jsre::Program &program() const noexcept { return prog_; }

        void set_limits(const Limits &l) noexcept { limits_ = l; }
        const Limits &limits() const noexcept { return limits_; }

        ExecResult exec(const char16_t *s, std::size_t n, std::size_t start, bool sticky, JsCaptures &out) const
        {
            return run<char16_t>(s, n, start, sticky, out);
        }

        ExecResult exec(const unsigned char *s, std::size_t n, std::size_t start, bool sticky, JsCaptures &out) const
        {
            return run<unsigned char>(s, n, start, sticky, out);
        }

    private:
        detail::jsre::Program prog_;
        Vector<char16_t> source_;
        unsigned flags_;
        bool valid_;
        Limits limits_;

        template <typename Unit>
        ExecResult run(const Unit *s, std::size_t n, std::size_t start, bool sticky, JsCaptures &out) const;
    };

    inline JsRegex JsRegex::compile(const char16_t *pat, std::size_t n, unsigned flags, Error *err)
    {
        JsRegex re;
        re.flags_ = flags;
        for (std::size_t i = 0; i < n; ++i)
            re.source_.push_back(pat[i]);
        if (err)
            *err = Error();
        if ((flags & UnicodeSets) && (flags & Unicode))
        {
            if (err)
                err->message = "Invalid flags";
            return re;
        }
        Vector<detail::jsre::Node> nodes;
        nodes.reserve(n + 4);
        detail::jsre::Parser parser(pat, n, flags, re.prog_, nodes);
        if (!parser.parse())
        {
            if (err)
            {
                err->message = parser.error();
                err->offset = parser.error_offset();
            }
            re.prog_ = detail::jsre::Program();
            return re;
        }
        detail::jsre::Compiler compiler(re.prog_, nodes, flags);
        compiler.compile(parser.root());
        re.valid_ = true;
        return re;
    }

    inline JsRegex JsRegex::compile(StringView pattern, unsigned flags, Error *err)
    {
        Vector<char16_t> u;
        u.reserve(pattern.size());
        for (std::size_t i = 0; i < pattern.size();)
        {
            std::uint32_t cp;
            i += detail::jsre::utf8_decode(pattern.data(), pattern.size(), i, cp);
            if (cp >= 0x10000)
            {
                cp -= 0x10000;
                u.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
                u.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
            }
            else
                u.push_back(static_cast<char16_t>(cp));
        }
        return compile(u.data(), u.size(), flags, err);
    }

    template <typename Unit>
    inline JsRegex::ExecResult JsRegex::run(const Unit *s, std::size_t n, std::size_t start, bool sticky, JsCaptures &out) const
    {
        using namespace detail::jsre;
        if (!valid_)
            detail::fatal("ct::JsRegex::exec: regex invalido");
        /* every span is written on a match, and every one is npos without */
        const std::size_t nspans = (prog_.ngroups + 1) * 2;
        if (out.spans.size() != nspans)
            refill<std::size_t>(out.spans, nspans, JsCaptures::npos);
        struct Blank
        {
            JsCaptures *out;
            std::size_t n;
            ~Blank()
            {
                if (out)
                    refill<std::size_t>(out->spans, n, JsCaptures::npos);
            }
        } blank = {&out, nspans};
        if (start > n)
            return NoMatch;
        if (n >= 0xFFFFFFFFu)
            return TooComplex;
        const bool wide = sizeof(Unit) > 1;
        std::size_t pos = start;
        if (wide && prog_.unicode && pos > 0 && pos < n && s[pos] >= 0xDC00 && s[pos] <= 0xDFFF &&
            s[pos - 1] >= 0xD800 && s[pos - 1] <= 0xDBFF)
            --pos;
        if (prog_.anchored && !sticky)
            sticky = true, pos = pos == 0 ? 0 : n + 1;
        out.hit_end = false;
        if (pos > n || n - pos < prog_.min_len)
            return out.hit_end = pos <= n, NoMatch;
        const bool looks = prog_.looks > 0 && !(wide && prog_.unicode);
        if (looks) /* on to the next character a match can begin with */
        {
            if (sticky && n - pos < static_cast<std::size_t>(prog_.looks))
                out.hit_end = true; /* (begins reads that many) */
            if (sticky ? !prog_.begins(s + pos) : (pos = prog_.next_start(s, pos, n)) >= n)
                return out.hit_end = out.hit_end || !sticky, NoMatch;
        }
        Runner<Unit> runner(prog_, s, n, limits_.max_steps, limits_.max_stack);
        for (;;)
        {
            const int st = runner.run(pos);
            out.hit_end = out.hit_end || runner.hit_end();
            if (st == 1)
            {
                const Vector<std::uint32_t> &c = runner.caps();
                for (std::size_t k = 0; k < c.size(); ++k)
                    out.spans[k] = c[k] == kNone ? static_cast<std::size_t>(JsCaptures::npos) : static_cast<std::size_t>(c[k]);
                blank.out = nullptr;
                return Matched;
            }
            if (st == 2)
                return TooComplex;
            if (sticky)
                return NoMatch;
            if (pos >= n)
                return out.hit_end = true, NoMatch;
            if (wide && prog_.unicode && s[pos] >= 0xD800 && s[pos] <= 0xDBFF && pos + 1 < n && s[pos + 1] >= 0xDC00 &&
                s[pos + 1] <= 0xDFFF)
                pos += 2;
            else
                ++pos;
            if (looks && (pos = prog_.next_start(s, pos, n)) >= n)
                return out.hit_end = true, NoMatch;
            if (n - pos < prog_.min_len)
                return out.hit_end = true, NoMatch;
        }
    }
}
