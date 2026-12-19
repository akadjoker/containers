#include <ct/xml_reader.hpp>

#include <gtest/gtest.h>

#include <cstring>
#include <string>

using ct::XmlReader;

namespace
{
    // Os eventos como texto: S<nome|uri> E<nome> T<dados> C<cdata> M<comentario> P<alvo|dados> D<nome|pub|sys> X<versao>
    // e no fim "!codigo@linha:coluna" num erro fatal.
    std::string trace(const char *text, bool fragment = false, XmlReader *keep = nullptr)
    {
        XmlReader own(text, std::strlen(text), fragment);
        XmlReader &r = keep ? *keep : own;
        std::string out;
        for (;;)
        {
            const XmlReader::Event e = r.next();
            switch (e)
            {
            case XmlReader::Event::StartElement:
                out += "S<" + std::string(r.name().data(), r.name().size()) + "|" + r.uri().c_str();
                for (std::size_t k = 0; k < r.attribute_count(); ++k)
                    out += " " + std::string(r.attribute(k).name.c_str()) + "=" + r.attribute(k).value.c_str() + "|" + r.attribute(k).uri.c_str();
                out += ">";
                break;
            case XmlReader::Event::EndElement: out += "E<" + std::string(r.name().data(), r.name().size()) + ">"; break;
            case XmlReader::Event::Text: out += "T<" + std::string(r.data().c_str()) + ">"; break;
            case XmlReader::Event::CData: out += "C<" + std::string(r.data().c_str()) + ">"; break;
            case XmlReader::Event::Comment: out += "M<" + std::string(r.data().c_str()) + ">"; break;
            case XmlReader::Event::PI: out += "P<" + std::string(r.name().data(), r.name().size()) + "|" + r.data().c_str() + ">"; break;
            case XmlReader::Event::Doctype: out += "D<" + std::string(r.name().data(), r.name().size()) + "|" + r.public_id().c_str() + "|" + r.system_id().c_str() + ">"; break;
            case XmlReader::Event::XmlDecl: out += "X<" + std::string(r.version().c_str()) + ">"; break;
            case XmlReader::Event::End: return out;
            case XmlReader::Event::Error:
            {
                std::size_t line, col;
                r.line_col(r.error().offset, line, col);
                out += "!" + std::to_string(static_cast<int>(r.error().code)) + "@" + std::to_string(line) + ":" + std::to_string(col);
                return out;
            }
            }
        }
    }
    std::string code_at(XmlReader::Err code, int line, int col) { return "!" + std::to_string(static_cast<int>(code)) + "@" + std::to_string(line) + ":" + std::to_string(col); }
}

TEST(XmlReader, Document)
{
    EXPECT_EQ(trace("<?xml version=\"1.0\"?>\n<!DOCTYPE r PUBLIC \"p\" \"s\"><!--c--><r a=\"1\"><?pi  d?>t&lt;&#65;&#x42;<![CDATA[<x>]]><e/></r>\n"),
              "X<1.0>D<r|p|s>M<c>S<r| a=1|>P<pi|d>T<t<AB>C<<x>>S<e|>E<e>E<r>");
}

TEST(XmlReader, Namespaces)
{
    EXPECT_EQ(trace("<r xmlns=\"u:d\" xmlns:q=\"u:q\"><q:x q:y=\"1\" y=\"2\" xml:lang=\"en\"/><z xmlns=\"\"/></r>"),
              "S<r|u:d xmlns=u:d|http://www.w3.org/2000/xmlns/ xmlns:q=u:q|http://www.w3.org/2000/xmlns/>S<q:x|u:q q:y=1|u:q y=2| xml:lang=en|http://www.w3.org/XML/1998/namespace>E<q:x>S<z| xmlns=|http://www.w3.org/2000/xmlns/>E<z>E<r>");
    XmlReader r("<p:a/>", 6);
    EXPECT_EQ(r.next(), XmlReader::Event::StartElement);
    EXPECT_EQ(r.uri(), "");
    EXPECT_EQ(r.local(), ct::StringView("p:a"));
    ASSERT_EQ(r.problems().size(), 1u);
    EXPECT_EQ(r.problems()[0].code, XmlReader::Err::NsPrefixUndefined);
}

TEST(XmlReader, NormalizesLinesAndAttributes)
{
    EXPECT_EQ(trace("<r a=\"x\ty\r\nz\">1\r\n2\r3</r>"), "S<r| a=x y z|>T<1\n2\n3>E<r>");
}

TEST(XmlReader, InternalEntities)
{
    EXPECT_EQ(trace("<!DOCTYPE r [<!ENTITY e \"v&#65;\"><!ENTITY f \"&e;&e;\">]><r a=\"&f;\">&f;</r>"), "D<r||>S<r| a=vAvA|>T<vAvA>E<r>");
    const char *bomb = "<!DOCTYPE r [<!ENTITY a \"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"><!ENTITY b \"&a;&a;&a;&a;&a;&a;&a;&a;&a;&a;&a;&a;&a;&a;&a;&a;\"><!ENTITY c \"&b;&b;&b;&b;&b;&b;&b;&b;&b;&b;&b;&b;&b;&b;&b;&b;\"><!ENTITY d \"&c;&c;&c;&c;&c;&c;&c;&c;&c;&c;&c;&c;&c;&c;&c;&c;\"><!ENTITY e \"&d;&d;&d;&d;&d;&d;&d;&d;&d;&d;&d;&d;&d;&d;&d;&d;\"><!ENTITY f \"&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;&e;\">]><r>&f;</r>";
    const std::string t = trace(bomb);
    EXPECT_NE(t.find("!" + std::to_string(static_cast<int>(XmlReader::Err::EntityLoop))), std::string::npos);
    EXPECT_EQ(trace("<!DOCTYPE r [<!ENTITY a \"&a;\">]><r>&a;</r>").substr(6, 3), "S<r");
}

TEST(XmlReader, ErrorsAtLibxml2Columns)
{
    // as colunas que o libxml2 diz (Chrome 159, DOMParser)
    using E = XmlReader::Err;
    EXPECT_EQ(trace("<root><a></root>"), "S<root|>S<a|>" + code_at(E::TagMismatch, 1, 17));
    EXPECT_EQ(trace("<root>"), "S<root|>" + code_at(E::PrematureEnd, 1, 7));
    EXPECT_EQ(trace(""), code_at(E::DocumentEmpty, 1, 1));
    EXPECT_EQ(trace("abc"), code_at(E::StartTagExpected, 1, 1));
    EXPECT_EQ(trace("<a x=\"1\" x=\"2\"/>"), code_at(E::AttrRedefined, 1, 15));
    EXPECT_EQ(trace("<a>&foo;</a>"), "S<a|>" + code_at(E::EntityUndefined, 1, 9));
    EXPECT_EQ(trace("<a>&#0;</a>"), "S<a|>" + code_at(E::CharRefInvalid, 1, 8));
    EXPECT_EQ(trace("<a/><b/>"), "S<a|>E<a>" + code_at(E::ExtraContent, 1, 5));
    EXPECT_EQ(trace("<a x=1/>"), code_at(E::AttValueQuote, 1, 6));
    EXPECT_EQ(trace("<a>\n<b>\n</c></a>"), "S<a|>T<\n>S<b|>T<\n>" + code_at(E::TagMismatch, 3, 5));
    EXPECT_EQ(trace("<a>]]></a>"), "S<a|>" + code_at(E::CdataEndInContent, 1, 4));
    EXPECT_EQ(trace("<a><!-- x -- y --></a>"), "S<a|>" + code_at(E::CommentDoubleHyphen, 1, 11));
    EXPECT_EQ(trace("<a b=\"<\"/>"), code_at(E::AttValueLt, 1, 7));
    XmlReader r("<a>&foo;</a>", 12);
    r.next();
    EXPECT_EQ(r.next(), XmlReader::Event::Error);
    EXPECT_EQ(r.error().a, "foo");
    EXPECT_EQ(r.next(), XmlReader::Event::Error);
}

TEST(XmlReader, Fragment)
{
    const char *f = "t<A x=\"1\"><q:b/></A>u";
    XmlReader r(f, std::strlen(f), true);
    r.bind(ct::StringView("q"), ct::StringView("u:q"));
    r.bind(ct::StringView(""), ct::StringView("u:d"));
    EXPECT_EQ(trace("", false, &r), "T<t>S<A|u:d x=1|>S<q:b|u:q>E<q:b>E<A>T<u>");
    EXPECT_EQ(trace("<a>", true), "S<a|>" + code_at(XmlReader::Err::PrematureEnd, 1, 4));
}

TEST(XmlReader, GarbageNeverCrashes)
{
    const char *seeds[] = {"<r a=\"1\"><![CDATA[x]]><?p d?><!--c-->&amp;</r>", "<!DOCTYPE r [<!ENTITY e \"v\">]><r>&e;</r>", "<p:a xmlns:p=\"u\"><p:b/></p:a>"};
    unsigned state = 12345;
    for (int round = 0; round < 20000; ++round)
    {
        std::string s = seeds[round % 3];
        for (int m = 0; m < 4; ++m)
        {
            state = state * 1103515245u + 12345u;
            const std::size_t at = (state >> 8) % (s.size() + 1);
            state = state * 1103515245u + 12345u;
            const char c = "<>&;\"'/![]-?x: \n"[(state >> 8) % 16];
            if ((state >> 20) & 1)
                s.insert(s.begin() + static_cast<long>(at), c);
            else if (at < s.size())
                s.erase(s.begin() + static_cast<long>(at));
        }
        XmlReader r(s.data(), s.size());
        int guard = 0;
        for (XmlReader::Event e = r.next(); e != XmlReader::Event::End && e != XmlReader::Event::Error; e = r.next())
            ASSERT_LT(++guard, 10000);
    }
}
