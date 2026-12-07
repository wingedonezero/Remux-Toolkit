#include "base/xml.h"

#include <format>

#include <expat.h>

#include "base/file_map.h"

namespace rtk {

namespace {

const std::string kEmpty;

// The tree as it grows. The open elements are the last child of each level,
// so a pointer to one stays good until it is closed: a level only gets a new
// child after its last one was closed.
struct Builder {
    XmlElement root;
    bool have_root = false;
    std::vector<XmlElement *> open;
    std::vector<std::string> comments_before;
};

// With namespaces on, expat hands a name out as "uri}name"; ElementTree writes that "{uri}name".
std::string fixed_name(const char *name) {
    const std::string_view view(name);
    return view.find('}') == std::string_view::npos ? std::string(view) : "{" + std::string(view);
}

void on_start(void *user, const XML_Char *name, const XML_Char **attributes) {
    auto &builder = *static_cast<Builder *>(user);
    XmlElement element;
    element.tag = fixed_name(name);
    for (size_t i = 0; attributes[i]; i += 2)
        element.attributes.emplace_back(fixed_name(attributes[i]), attributes[i + 1]);
    if (builder.open.empty()) {
        builder.root = std::move(element);
        builder.have_root = true;
        builder.open.push_back(&builder.root);
    } else {
        XmlElement *parent = builder.open.back();
        parent->children.push_back(std::move(element));
        builder.open.push_back(&parent->children.back());
    }
}

void on_end(void *user, const XML_Char *) {
    auto &builder = *static_cast<Builder *>(user);
    if (!builder.open.empty()) builder.open.pop_back();
}

void on_text(void *user, const XML_Char *text, int length) {
    auto &builder = *static_cast<Builder *>(user);
    // only what stands before the element's first child is its text
    if (!builder.open.empty() && builder.open.back()->children.empty())
        builder.open.back()->text.append(text, static_cast<size_t>(length));
}

void on_comment(void *user, const XML_Char *text) {
    auto &builder = *static_cast<Builder *>(user);
    if (!builder.have_root) builder.comments_before.emplace_back(text);
}

void collect_mut(XmlElement &element, std::string_view tag, std::vector<XmlElement *> &out) {
    if (element.tag == tag) out.push_back(&element);
    for (XmlElement &child : element.children) collect_mut(child, tag, out);
}

// Text with the characters XML keeps for itself written as entities.
std::string escaped(std::string_view text, bool attribute) {
    std::string out;
    for (const char c : text) {
        if (c == '&')
            out += "&amp;";
        else if (c == '<')
            out += "&lt;";
        else if (c == '>')
            out += "&gt;";
        else if (attribute && c == '"')
            out += "&quot;";
        else
            out += c;
    }
    return out;
}

bool blank(std::string_view text) {
    return text.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

void write_element(const XmlElement &element, int depth, bool indented, std::string &out) {
    if (indented) out.append(static_cast<size_t>(depth) * 2, ' ');
    out += "<" + element.tag;
    for (const auto &[name, value] : element.attributes) out += " " + name + "=\"" + escaped(value, true) + "\"";
    const bool has_text = !blank(element.text);
    if (element.children.empty() && element.text.empty()) {
        out += "/>";
    } else if (element.children.empty()) {
        out += ">" + escaped(element.text, false) + "</" + element.tag + ">";
    } else if (has_text) {
        // text and elements together: on one line, as they stand
        out += ">" + escaped(element.text, false);
        for (const XmlElement &child : element.children) write_element(child, 0, false, out);
        out += "</" + element.tag + ">";
    } else {
        out += ">\n";
        for (const XmlElement &child : element.children) write_element(child, depth + 1, true, out);
        out.append(static_cast<size_t>(depth) * 2, ' ');
        out += "</" + element.tag + ">";
    }
    if (indented) out += "\n";
}

void collect(const XmlElement &element, std::string_view tag, std::vector<const XmlElement *> &out) {
    if (element.tag == tag) out.push_back(&element);
    for (const XmlElement &child : element.children) collect(child, tag, out);
}

} // namespace

const std::string &XmlElement::get(std::string_view name) const {
    for (const auto &[key, value] : attributes)
        if (key == name) return value;
    return kEmpty;
}

const XmlElement *XmlElement::find(std::string_view name) const {
    for (const XmlElement &child : children)
        if (child.tag == name) return &child;
    return nullptr;
}

std::vector<const XmlElement *> XmlElement::findall(std::string_view name) const {
    std::vector<const XmlElement *> out;
    for (const XmlElement &child : children)
        if (child.tag == name) out.push_back(&child);
    return out;
}

std::vector<const XmlElement *> XmlElement::iter(std::string_view name) const {
    std::vector<const XmlElement *> out;
    collect(*this, name, out);
    return out;
}

XmlElement *XmlElement::find(std::string_view name) {
    for (XmlElement &child : children)
        if (child.tag == name) return &child;
    return nullptr;
}

std::vector<XmlElement *> XmlElement::iter(std::string_view name) {
    std::vector<XmlElement *> out;
    collect_mut(*this, name, out);
    return out;
}

Result<XmlElement> parse_xml(std::string_view bytes) {
    auto document = parse_xml_document(bytes);
    if (!document) return std::unexpected(document.error());
    return std::move(document->root);
}

std::string write_xml(const XmlDocument &document) {
    std::string out = "<?xml version='1.0' encoding='UTF-8'?>\n";
    for (const std::string &comment : document.comments_before) out += "<!--" + comment + "-->\n";
    write_element(document.root, 0, true, out);
    return out;
}

Result<XmlDocument> parse_xml_document(std::string_view bytes) {
    XML_Parser parser = XML_ParserCreateNS(nullptr, '}');
    if (!parser) return fail(Msg::XmlUnreadable, "the XML parser could not be made");
    Builder builder;
    XML_SetUserData(parser, &builder);
    XML_SetElementHandler(parser, on_start, on_end);
    XML_SetCharacterDataHandler(parser, on_text);
    XML_SetCommentHandler(parser, on_comment);
    const XML_Status status = XML_Parse(parser, bytes.data(), static_cast<int>(bytes.size()), /*isFinal=*/1);
    std::string fault;
    if (status != XML_STATUS_OK)
        fault = std::format("{}: line {}, column {}", XML_ErrorString(XML_GetErrorCode(parser)),
                            XML_GetCurrentLineNumber64(parser), XML_GetCurrentColumnNumber64(parser));
    XML_ParserFree(parser);
    if (!fault.empty()) return fail(Msg::XmlUnreadable, fault);
    if (!builder.have_root) return fail(Msg::XmlUnreadable, "no element found");
    return XmlDocument{std::move(builder.comments_before), std::move(builder.root)};
}

struct XmlStream::State {
    XML_Parser parser = nullptr;
    std::string tag;
    std::function<void(const XmlElement &)> on_element;
    XmlElement root;                // the outermost element of the name that is open now
    std::vector<XmlElement *> open; // it and the open elements inside it
    std::string fault;

    static void started(void *user, const XML_Char *name, const XML_Char **attributes) {
        auto &state = *static_cast<State *>(user);
        std::string tag = fixed_name(name);
        if (state.open.empty() && tag != state.tag) return;
        XmlElement element;
        element.tag = std::move(tag);
        for (size_t i = 0; attributes[i]; i += 2)
            element.attributes.emplace_back(fixed_name(attributes[i]), attributes[i + 1]);
        if (state.open.empty()) {
            state.root = std::move(element);
            state.open.push_back(&state.root);
        } else {
            XmlElement *parent = state.open.back();
            parent->children.push_back(std::move(element));
            state.open.push_back(&parent->children.back());
        }
    }
    static void ended(void *user, const XML_Char *) {
        auto &state = *static_cast<State *>(user);
        if (state.open.empty()) return;
        XmlElement *element = state.open.back();
        state.open.pop_back();
        if (element->tag != state.tag) return;
        state.on_element(*element);
        // elem.clear(): the element stays where it is, with nothing in it
        element->children.clear();
        element->attributes.clear();
        element->text.clear();
    }
    static void text(void *user, const XML_Char *chars, int length) {
        auto &state = *static_cast<State *>(user);
        if (!state.open.empty() && state.open.back()->children.empty())
            state.open.back()->text.append(chars, static_cast<size_t>(length));
    }
};

XmlStream::XmlStream(std::string tag, std::function<void(const XmlElement &)> on_element)
    : state_(std::make_unique<State>()) {
    state_->tag = std::move(tag);
    state_->on_element = std::move(on_element);
    state_->parser = XML_ParserCreateNS(nullptr, '}');
    if (!state_->parser) {
        state_->fault = "the XML parser could not be made";
        return;
    }
    XML_SetUserData(state_->parser, state_.get());
    XML_SetElementHandler(state_->parser, State::started, State::ended);
    XML_SetCharacterDataHandler(state_->parser, State::text);
}

XmlStream::~XmlStream() {
    if (state_->parser) XML_ParserFree(state_->parser);
}

Result<void> XmlStream::feed(std::string_view bytes, bool last) {
    State &state = *state_;
    if (!state.fault.empty()) return fail(Msg::XmlUnreadable, state.fault);
    // (a piece is far below what an int holds: a larger one goes in parts)
    const size_t part = size_t{1} << 30;
    for (size_t at = 0;; at += part) {
        const std::string_view piece = at < bytes.size() ? bytes.substr(at, part) : std::string_view();
        const bool final_piece = last && at + part >= bytes.size();
        if (piece.empty() && !final_piece) break;
        if (XML_Parse(state.parser, piece.data(), static_cast<int>(piece.size()), final_piece ? 1 : 0) !=
            XML_STATUS_OK) {
            state.fault =
                std::format("{}: line {}, column {}", XML_ErrorString(XML_GetErrorCode(state.parser)),
                            XML_GetCurrentLineNumber64(state.parser), XML_GetCurrentColumnNumber64(state.parser));
            return fail(Msg::XmlUnreadable, state.fault);
        }
        if (final_piece) {
            state.fault = "the document has ended";
            break;
        }
    }
    return {};
}

Result<XmlElement> read_xml_file(const std::string &path) {
    const Result<MappedFile> file = MappedFile::open(path);
    if (!file) return fail(Msg::XmlUnreadable, file.error().text);
    const std::span<const uint8_t> bytes = file->bytes();
    return parse_xml(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
}

} // namespace rtk
