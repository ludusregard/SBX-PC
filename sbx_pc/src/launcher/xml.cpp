#include "launcher/xml.h"

#include "launcher/paths.h"

#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace launcher::xml {

bool ReadFile(const std::filesystem::path& file, std::string& text) {
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    return false;
  }
  text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  for (size_t c; (c = text.find("<!--")) != std::string::npos;) {
    const size_t e = text.find("-->", c);
    text.erase(c, e == std::string::npos ? std::string::npos : e + 3 - c);
  }
  return true;
}

bool WriteFile(const std::filesystem::path& file, const std::string& text, std::string& error) {
  std::error_code ec;
  if (file.has_parent_path()) {
    std::filesystem::create_directories(file.parent_path(), ec);
  }
  std::filesystem::path temp = file;
  temp += ".tmp";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(text.data(), std::streamsize(text.size()));
    if (!out) {
      error = "can't write " + Utf8(temp);
      return false;
    }
  }
  std::filesystem::rename(temp, file, ec);
  if (ec) {
    error = "can't replace " + Utf8(file) + ": " + ec.message();
    return false;
  }
  return true;
}

std::string Attr(const std::string& name, const std::string& value) {
  std::string out = " " + name + "=\"";
  for (char c : value) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '"': out += "&quot;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      default: out += c;
    }
  }
  return out + "\"";
}

std::vector<Element> Elements(const std::string& text, const std::string& tag) {
  std::vector<Element> out;
  for (size_t at = 0; (at = text.find("<" + tag, at)) != std::string::npos;) {
    const size_t after_at = at + 1 + tag.size();
    const char after = after_at < text.size() ? text[after_at] : '>';
    if (!std::isspace(static_cast<unsigned char>(after)) && after != '>' && after != '/') {
      at = after_at;
      continue;  // a longer name (<Files ...)
    }
    const size_t close = text.find('>', at);
    if (close == std::string::npos) {
      break;
    }
    Element element;
    element.head = text.substr(at, close + 1 - at);
    if (text[close - 1] == '/') {
      at = close + 1;
    } else {
      const std::string end_tag = "</" + tag + ">";
      const size_t end = text.find(end_tag, close + 1);
      const size_t body_end = end == std::string::npos ? text.size() : end;
      element.body = text.substr(close + 1, body_end - close - 1);
      at = end == std::string::npos ? text.size() : end + end_tag.size();
    }
    out.push_back(std::move(element));
  }
  return out;
}

}  // namespace launcher::xml
