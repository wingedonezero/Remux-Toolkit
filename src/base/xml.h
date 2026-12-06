// An XML file as a tree of elements: Subtitle Edit's word and rule lists
// (src/ocr), and a Matroska chapter file, which is also changed and written
// again (src/mux/chapters). Read with expat, the parser Python's own xml.etree.ElementTree is
// built on, and laid out the way ElementTree lays a document out, so the
// ports of the Python code that walk these files read the same things:
//
//   tag         the element's name; with a namespace, "{uri}name"
//   attributes  in the document's order; names as tags are named
//   text        the character data between the element's start and its
//               first child (or its end); what comes after a child is not
//               kept (ElementTree calls that the child's tail, and nothing
//               in the app reads it)
//
// Comments and processing instructions are passed over, but for the comments
// that stand before the root element, which a document keeps.
//
// The only file of ours that includes expat.

#ifndef RTK_BASE_XML_H
#define RTK_BASE_XML_H

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/error.h"

namespace rtk {

struct XmlElement {
    std::string tag;
    std::vector<std::pair<std::string, std::string>> attributes;
    std::string text;
    std::vector<XmlElement> children;

    // elem.get(name, ""): the attribute's value, or empty when it has none of that name.
    const std::string &get(std::string_view name) const;
    // elem.find(tag): the first direct child of that name, or null.
    const XmlElement *find(std::string_view tag) const;
    // elem.findall(tag): the direct children of that name, in order.
    std::vector<const XmlElement *> findall(std::string_view tag) const;
    // elem.iter(tag): this element when it has that name, and every element below it that has, in document order.
    std::vector<const XmlElement *> iter(std::string_view tag) const;
    // The same two for a tree that is changed.
    XmlElement *find(std::string_view tag);
    std::vector<XmlElement *> iter(std::string_view tag);
};

// A whole document: its root, and the comments that stand before it.
struct XmlDocument {
    std::vector<std::string> comments_before; // each without its "<!--" and "-->"
    XmlElement root;
};

// The document's root element. Fails with XmlUnreadable and expat's own
// words for the fault ("mismatched tag: line 3, column 7").
Result<XmlElement> parse_xml(std::string_view bytes);
// The same of a file; fails the same way when the file cannot be opened.
Result<XmlElement> read_xml_file(const std::string &path);
// The document with what stands before its root.
Result<XmlDocument> parse_xml_document(std::string_view bytes);

// A document too large to hold as one tree (the JMdict dictionary), read
// piece by piece as ElementTree's iterparse reads one: every element of
// the name `tag`, wherever it stands, is handed over whole as it ends,
// with what is in it, and is then emptied (as the Python code empties it:
// an element of that name inside another is handed over first, and is
// empty when the outer one is). Nothing else of the document is kept.
class XmlStream {
  public:
    XmlStream(std::string tag, std::function<void(const XmlElement &)> on_element);
    ~XmlStream();
    XmlStream(const XmlStream &) = delete;
    XmlStream &operator=(const XmlStream &) = delete;
    // The next bytes of the document; `last`: there are no more after
    // them. Fails as parse_xml fails, and goes on failing after that.
    Result<void> feed(std::string_view bytes, bool last = false);

  private:
    struct State;
    std::unique_ptr<State> state_;
};

// A document as text, laid out as lxml lays one out when it is asked to print
// prettily (the Python app writes its chapter files so): the declaration
// "<?xml version='1.0' encoding='UTF-8'?>", the comments before the root, and
// every element on a line of its own, two spaces deeper than the one it is
// in; an element with nothing in it as "<Name/>"; an element with text and
// elements both on one line, as it is. In text "&", "<" and ">" are written
// as entities, in an attribute's value the double quote too. An element's
// text that is only white space counts for nothing where the element has
// elements in it. UTF-8, lines ending "\n".
std::string write_xml(const XmlDocument &document);

} // namespace rtk

#endif
