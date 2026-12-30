#include "hs/http/parser.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hs::http {

namespace {

constexpr std::size_t kMaxLeadingEmptyLines = 8;
constexpr std::size_t kMaxInitialBodyReserve = 64 * 1024;

bool is_tchar(unsigned char c) noexcept {
  if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
    return true;
  }
  switch (c) {
    case '!':
    case '#':
    case '$':
    case '%':
    case '&':
    case '\'':
    case '*':
    case '+':
    case '-':
    case '.':
    case '^':
    case '_':
    case '`':
    case '|':
    case '~':
      return true;
    default:
      return false;
  }
}

bool is_valid_field_value_char(unsigned char c) noexcept {
  return c == 0x09 || c == 0x20 || (c >= 0x21 && c <= 0x7E) || c >= 0x80;
}

int hex_digit(unsigned char c) noexcept {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'A' && c <= 'F') {
    return 10 + (c - 'A');
  }
  if (c >= 'a' && c <= 'f') {
    return 10 + (c - 'a');
  }
  return -1;
}

std::string_view trim_ows(std::string_view s) noexcept {
  std::size_t start = 0;
  while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) {
    ++start;
  }
  std::size_t end = s.size();
  while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t')) {
    --end;
  }
  return s.substr(start, end - start);
}

bool is_valid_host_value(std::string_view host) noexcept {
  for (char ch : host) {
    if (ch == ' ' || ch == '\t' || ch == '/' || ch == '?' || ch == '#' || ch == '@') {
      return false;
    }
  }
  const std::size_t colon = host.find(':');
  if (colon != std::string_view::npos) {
    const std::string_view port = host.substr(colon + 1);
    if (port.empty()) {
      return false;
    }
    for (char ch : port) {
      if (ch < '0' || ch > '9') {
        return false;
      }
    }
  }
  return true;
}

}  // namespace

struct RequestParser::Impl {
  enum class Phase {
    LeadingCrLf,
    RequestLine,
    Headers,
    BodyFixed,
    ChunkSizeLine,
    ChunkData,
    ChunkDataCr,
    ChunkDataLf,
    ChunkTrailers,
    Complete,
    Error,
  };

  ParserLimits limits;
  Phase phase = Phase::LeadingCrLf;
  HttpRequest req;
  std::string line_buf;
  bool pending_cr = false;
  std::size_t leading_empty_lines = 0;
  std::size_t header_bytes = 0;
  std::size_t header_count = 0;
  std::size_t body_remaining = 0;
  std::size_t chunk_remaining = 0;
  std::size_t decoded_body_size = 0;
  std::size_t trailer_bytes = 0;
  std::size_t trailer_count = 0;
  bool headers_complete = false;
  bool has_partial_data = false;
  int error_status = 0;
  std::string_view error_message;

  explicit Impl(ParserLimits lim) : limits(lim) {}

  ParseState fail(int status, std::string_view message) noexcept {
    phase = Phase::Error;
    error_status = status;
    error_message = message;
    return ParseState::Error;
  }

  void reset() {
    phase = Phase::LeadingCrLf;
    req = HttpRequest{};
    line_buf.clear();
    pending_cr = false;
    leading_empty_lines = 0;
    header_bytes = 0;
    header_count = 0;
    body_remaining = 0;
    chunk_remaining = 0;
    decoded_body_size = 0;
    trailer_bytes = 0;
    trailer_count = 0;
    headers_complete = false;
    has_partial_data = false;
    error_status = 0;
    error_message = {};
  }

  bool parse_request_line() {
    const std::string_view line{line_buf};
    const std::size_t sp1 = line.find(' ');
    if (sp1 == std::string_view::npos || sp1 == 0) {
      fail(400, "Malformed request line");
      return false;
    }
    const std::size_t sp2 = line.find(' ', sp1 + 1);
    if (sp2 == std::string_view::npos || sp2 == sp1 + 1) {
      fail(400, "Malformed request line");
      return false;
    }
    if (line.find(' ', sp2 + 1) != std::string_view::npos) {
      fail(400, "Malformed request line");
      return false;
    }

    const std::string_view method_sv = line.substr(0, sp1);
    const std::string_view target_sv = line.substr(sp1 + 1, sp2 - sp1 - 1);
    const std::string_view version_sv = line.substr(sp2 + 1);

    for (char ch : method_sv) {
      if (!is_tchar(static_cast<unsigned char>(ch))) {
        fail(400, "Invalid method token");
        return false;
      }
    }
    req.method_text.assign(method_sv);
    req.method = method_from_string(method_sv);

    if (!split_target(target_sv, req.path, req.query)) {
      fail(400, "Invalid request target");
      return false;
    }
    req.target.assign(target_sv);

    if (version_sv.size() != 8 || version_sv.substr(0, 5) != "HTTP/" ||
        version_sv[5] < '0' || version_sv[5] > '9' || version_sv[6] != '.' ||
        version_sv[7] < '0' || version_sv[7] > '9') {
      fail(400, "Malformed HTTP version");
      return false;
    }
    const int major = version_sv[5] - '0';
    const int minor = version_sv[7] - '0';
    if (major == 1 && (minor == 0 || minor == 1)) {
      req.version = Version{major, minor};
    } else {
      fail(505, "HTTP Version Not Supported");
      return false;
    }

    line_buf.clear();
    phase = Phase::Headers;
    return true;
  }

  bool validate_field_line(std::string_view& name_out, std::string_view& val_out) {
    if (line_buf[0] == ' ' || line_buf[0] == '\t') {
      fail(400, "Obsolete line folding not allowed");
      return false;
    }

    const std::size_t colon = line_buf.find(':');
    if (colon == std::string::npos || colon == 0) {
      fail(400, "Malformed header field");
      return false;
    }

    const std::string_view name{line_buf.data(), colon};
    for (char ch : name) {
      if (!is_tchar(static_cast<unsigned char>(ch))) {
        fail(400, "Invalid header field name");
        return false;
      }
    }

    const std::string_view val = trim_ows(std::string_view{line_buf}.substr(colon + 1));
    for (char ch : val) {
      if (!is_valid_field_value_char(static_cast<unsigned char>(ch))) {
        fail(400, "Invalid header field value");
        return false;
      }
    }

    name_out = name;
    val_out = val;
    return true;
  }

  bool parse_header_line() {
    if (line_buf.empty()) {
      return finalize_headers();
    }

    std::string_view name;
    std::string_view val;
    if (!validate_field_line(name, val)) {
      return false;
    }

    ++header_count;
    if (header_count > limits.max_headers) {
      fail(431, "Too many headers");
      return false;
    }

    req.headers.add(std::string(name), std::string(val));
    line_buf.clear();
    return true;
  }

  bool finalize_headers() {
    // 1. Host header validation.
    const auto hosts = req.headers.get_all("Host");
    if (hosts.size() > 1) {
      fail(400, "Duplicate Host header");
      return false;
    }
    if (req.version == Version{1, 1} && hosts.empty()) {
      fail(400, "Missing Host header");
      return false;
    }
    if (hosts.size() == 1 && !is_valid_host_value(hosts[0])) {
      fail(400, "Invalid Host header");
      return false;
    }

    // 2. Request smuggling guard: CL + TE forbidden.
    const bool has_te = req.headers.contains("Transfer-Encoding");
    const bool has_cl = req.headers.contains("Content-Length");
    if (has_te && has_cl) {
      fail(400, "Conflicting Transfer-Encoding and Content-Length");
      return false;
    }

    // 3. Transfer-Encoding handling (chunked supported in HTTP/1.1).
    if (has_te) {
      if (req.version == Version{1, 0}) {
        fail(400, "Transfer-Encoding not allowed in HTTP/1.0");
        return false;
      }
      std::vector<std::string_view> tokens;
      for (std::string_view field : req.headers.get_all("Transfer-Encoding")) {
        std::size_t pos = 0;
        while (pos <= field.size()) {
          const std::size_t comma = field.find(',', pos);
          const std::string_view part =
              (comma == std::string_view::npos) ? field.substr(pos)
                                                : field.substr(pos, comma - pos);
          const std::string_view tok = trim_ows(part);
          if (!tok.empty()) {
            tokens.push_back(tok);
          }
          if (comma == std::string_view::npos) {
            break;
          }
          pos = comma + 1;
        }
      }
      if (tokens.empty()) {
        fail(400, "Empty Transfer-Encoding");
        return false;
      }
      if (tokens.size() == 1 && iequals(tokens[0], "chunked")) {
        headers_complete = true;
        phase = Phase::ChunkSizeLine;
        return true;
      }
      bool all_chunked = true;
      for (std::string_view tok : tokens) {
        if (!iequals(tok, "chunked")) {
          all_chunked = false;
          break;
        }
      }
      if (all_chunked) {
        fail(400, "Duplicate chunked Transfer-Encoding");
        return false;
      }
      fail(501, "Transfer-Encoding not implemented");
      return false;
    }

    // 4. Content-Length parsing & agreement check.
    std::optional<std::size_t> content_length;
    if (has_cl) {
      for (std::string_view field : req.headers.get_all("Content-Length")) {
        std::size_t pos = 0;
        while (true) {
          const std::size_t comma = field.find(',', pos);
          const std::string_view part =
              (comma == std::string_view::npos) ? field.substr(pos)
                                                : field.substr(pos, comma - pos);
          const std::string_view item = trim_ows(part);
          if (item.empty()) {
            fail(400, "Invalid Content-Length");
            return false;
          }
          std::size_t val = 0;
          for (char ch : item) {
            if (ch < '0' || ch > '9') {
              fail(400, "Invalid Content-Length");
              return false;
            }
            const std::size_t digit = static_cast<std::size_t>(ch - '0');
            if (val > (std::numeric_limits<std::size_t>::max() - digit) / 10) {
              fail(400, "Content-Length overflow");
              return false;
            }
            val = val * 10 + digit;
          }
          if (content_length.has_value() && *content_length != val) {
            fail(400, "Conflicting Content-Length values");
            return false;
          }
          content_length = val;
          if (comma == std::string_view::npos) {
            break;
          }
          pos = comma + 1;
        }
      }
      if (content_length.value() > limits.max_body) {
        fail(413, "Payload Too Large");
        return false;
      }
    }

    headers_complete = true;
    const std::size_t body_len = content_length.value_or(0);
    if (body_len == 0) {
      phase = Phase::Complete;
      return true;
    }
    body_remaining = body_len;
    req.body.reserve(std::min<std::size_t>(body_len, kMaxInitialBodyReserve));
    phase = Phase::BodyFixed;
    return true;
  }

  bool parse_chunk_size_line() {
    const std::string_view line{line_buf};
    const std::size_t semi = line.find(';');
    std::string_view size_part = (semi == std::string_view::npos) ? line : line.substr(0, semi);

    if (semi != std::string_view::npos) {
      const std::string_view ext_part = line.substr(semi + 1);
      for (char ch : ext_part) {
        if (!is_valid_field_value_char(static_cast<unsigned char>(ch))) {
          fail(400, "Invalid chunk extension");
          return false;
        }
      }
      // Allow BWS (SP / HTAB) immediately before ';'.
      while (!size_part.empty() && (size_part.back() == ' ' || size_part.back() == '\t')) {
        size_part.remove_suffix(1);
      }
    }

    if (size_part.empty()) {
      fail(400, "Empty chunk size");
      return false;
    }

    std::size_t chunk_size = 0;
    for (char ch : size_part) {
      const int d = hex_digit(static_cast<unsigned char>(ch));
      if (d < 0) {
        fail(400, "Invalid chunk size");
        return false;
      }
      const std::size_t digit = static_cast<std::size_t>(d);
      if (chunk_size > (std::numeric_limits<std::size_t>::max() - digit) / 16) {
        fail(400, "Chunk size overflow");
        return false;
      }
      chunk_size = chunk_size * 16 + digit;
    }

    if (chunk_size > limits.max_body || decoded_body_size > limits.max_body - chunk_size) {
      fail(413, "Payload Too Large");
      return false;
    }

    line_buf.clear();
    if (chunk_size == 0) {
      phase = Phase::ChunkTrailers;
    } else {
      chunk_remaining = chunk_size;
      phase = Phase::ChunkData;
    }
    return true;
  }

  bool parse_trailer_line() {
    if (line_buf.empty()) {
      phase = Phase::Complete;
      return true;
    }

    std::string_view name;
    std::string_view val;
    if (!validate_field_line(name, val)) {
      return false;
    }

    ++trailer_count;
    if (trailer_count > limits.max_headers) {
      fail(431, "Too many trailer headers");
      return false;
    }

    // Valid trailers are intentionally discarded per contract.
    line_buf.clear();
    return true;
  }
};

RequestParser::RequestParser(ParserLimits limits) : impl_(std::make_unique<Impl>(limits)) {}

RequestParser::~RequestParser() = default;

RequestParser::RequestParser(const RequestParser& other)
    : impl_(other.impl_ ? std::make_unique<Impl>(*other.impl_)
                        : std::make_unique<Impl>(ParserLimits{})) {}

RequestParser& RequestParser::operator=(const RequestParser& other) {
  if (this != &other) {
    impl_ = other.impl_ ? std::make_unique<Impl>(*other.impl_)
                        : std::make_unique<Impl>(ParserLimits{});
  }
  return *this;
}

RequestParser::RequestParser(RequestParser&& other) noexcept = default;
RequestParser& RequestParser::operator=(RequestParser&& other) noexcept = default;

ParseState RequestParser::feed(std::string_view data, std::size_t& consumed) {
  consumed = 0;
  if (impl_->phase == Impl::Phase::Complete) {
    return ParseState::Complete;
  }
  if (impl_->phase == Impl::Phase::Error) {
    return ParseState::Error;
  }
  if (data.empty()) {
    return ParseState::Incomplete;
  }

  while (consumed < data.size()) {
    if (impl_->phase == Impl::Phase::Complete) {
      return ParseState::Complete;
    }
    if (impl_->phase == Impl::Phase::Error) {
      return ParseState::Error;
    }

    const char ch = data[consumed];

    switch (impl_->phase) {
      case Impl::Phase::LeadingCrLf: {
        impl_->has_partial_data = true;
        if (impl_->pending_cr) {
          ++consumed;
          if (ch != '\n') {
            return impl_->fail(400, "Bare CR before request line");
          }
          impl_->pending_cr = false;
          ++impl_->leading_empty_lines;
          if (impl_->leading_empty_lines > kMaxLeadingEmptyLines) {
            return impl_->fail(400, "Too many leading empty lines");
          }
        } else if (ch == '\r') {
          ++consumed;
          impl_->pending_cr = true;
        } else {
          impl_->phase = Impl::Phase::RequestLine;
        }
        break;
      }

      case Impl::Phase::RequestLine: {
        impl_->has_partial_data = true;
        if (impl_->pending_cr) {
          ++consumed;
          if (ch != '\n') {
            return impl_->fail(400, "Bare CR in request line");
          }
          impl_->pending_cr = false;
          if (!impl_->parse_request_line()) {
            return ParseState::Error;
          }
        } else if (ch == '\0') {
          ++consumed;
          return impl_->fail(400, "NUL byte in request line");
        } else if (ch == '\r') {
          ++consumed;
          impl_->pending_cr = true;
        } else if (ch == '\n') {
          ++consumed;
          if (!impl_->parse_request_line()) {
            return ParseState::Error;
          }
        } else {
          ++consumed;
          impl_->line_buf.push_back(ch);
          if (impl_->line_buf.size() > impl_->limits.max_request_line) {
            return impl_->fail(414, "Request line too long");
          }
        }
        break;
      }

      case Impl::Phase::Headers: {
        impl_->has_partial_data = true;
        if (impl_->pending_cr) {
          ++consumed;
          ++impl_->header_bytes;
          if (impl_->header_bytes > impl_->limits.max_header_bytes) {
            return impl_->fail(431, "Header section too large");
          }
          if (ch != '\n') {
            return impl_->fail(400, "Bare CR in headers");
          }
          impl_->pending_cr = false;
          if (!impl_->parse_header_line()) {
            return ParseState::Error;
          }
        } else if (ch == '\0') {
          ++consumed;
          return impl_->fail(400, "NUL byte in headers");
        } else {
          ++consumed;
          ++impl_->header_bytes;
          if (impl_->header_bytes > impl_->limits.max_header_bytes) {
            return impl_->fail(431, "Header section too large");
          }
          if (ch == '\r') {
            impl_->pending_cr = true;
          } else if (ch == '\n') {
            if (!impl_->parse_header_line()) {
              return ParseState::Error;
            }
          } else {
            impl_->line_buf.push_back(ch);
          }
        }
        break;
      }

      case Impl::Phase::BodyFixed: {
        impl_->has_partial_data = true;
        const std::size_t avail = data.size() - consumed;
        const std::size_t take = std::min(avail, impl_->body_remaining);
        impl_->req.body.append(data.data() + consumed, take);
        consumed += take;
        impl_->body_remaining -= take;
        if (impl_->body_remaining == 0) {
          impl_->phase = Impl::Phase::Complete;
          return ParseState::Complete;
        }
        break;
      }

      case Impl::Phase::ChunkSizeLine: {
        impl_->has_partial_data = true;
        if (impl_->pending_cr) {
          ++consumed;
          if (ch != '\n') {
            return impl_->fail(400, "Bare CR in chunk size line");
          }
          impl_->pending_cr = false;
          if (!impl_->parse_chunk_size_line()) {
            return ParseState::Error;
          }
        } else if (ch == '\0') {
          ++consumed;
          return impl_->fail(400, "NUL byte in chunk size line");
        } else if (ch == '\r') {
          ++consumed;
          impl_->pending_cr = true;
        } else if (ch == '\n') {
          ++consumed;
          if (!impl_->parse_chunk_size_line()) {
            return ParseState::Error;
          }
        } else {
          ++consumed;
          impl_->line_buf.push_back(ch);
          if (impl_->line_buf.size() > impl_->limits.max_request_line) {
            return impl_->fail(400, "Chunk size line too long");
          }
        }
        break;
      }

      case Impl::Phase::ChunkData: {
        impl_->has_partial_data = true;
        const std::size_t avail = data.size() - consumed;
        const std::size_t take = std::min(avail, impl_->chunk_remaining);
        impl_->req.body.append(data.data() + consumed, take);
        consumed += take;
        impl_->decoded_body_size += take;
        impl_->chunk_remaining -= take;
        if (impl_->chunk_remaining == 0) {
          impl_->phase = Impl::Phase::ChunkDataCr;
        }
        break;
      }

      case Impl::Phase::ChunkDataCr: {
        impl_->has_partial_data = true;
        ++consumed;
        if (ch != '\r') {
          return impl_->fail(400, "Expected CR after chunk data");
        }
        impl_->phase = Impl::Phase::ChunkDataLf;
        break;
      }

      case Impl::Phase::ChunkDataLf: {
        impl_->has_partial_data = true;
        ++consumed;
        if (ch != '\n') {
          return impl_->fail(400, "Expected LF after chunk data");
        }
        impl_->phase = Impl::Phase::ChunkSizeLine;
        break;
      }

      case Impl::Phase::ChunkTrailers: {
        impl_->has_partial_data = true;
        if (impl_->pending_cr) {
          ++consumed;
          ++impl_->trailer_bytes;
          if (impl_->trailer_bytes > impl_->limits.max_header_bytes) {
            return impl_->fail(431, "Trailer section too large");
          }
          if (ch != '\n') {
            return impl_->fail(400, "Bare CR in chunk trailers");
          }
          impl_->pending_cr = false;
          if (!impl_->parse_trailer_line()) {
            return ParseState::Error;
          }
        } else if (ch == '\0') {
          ++consumed;
          return impl_->fail(400, "NUL byte in chunk trailers");
        } else {
          ++consumed;
          ++impl_->trailer_bytes;
          if (impl_->trailer_bytes > impl_->limits.max_header_bytes) {
            return impl_->fail(431, "Trailer section too large");
          }
          if (ch == '\r') {
            impl_->pending_cr = true;
          } else if (ch == '\n') {
            if (!impl_->parse_trailer_line()) {
              return ParseState::Error;
            }
          } else {
            impl_->line_buf.push_back(ch);
          }
        }
        break;
      }

      case Impl::Phase::Complete:
        return ParseState::Complete;
      case Impl::Phase::Error:
        return ParseState::Error;
    }
  }

  if (impl_->phase == Impl::Phase::Complete) {
    return ParseState::Complete;
  }
  if (impl_->phase == Impl::Phase::Error) {
    return ParseState::Error;
  }
  return ParseState::Incomplete;
}

bool RequestParser::headers_complete() const noexcept {
  return impl_->headers_complete;
}

bool RequestParser::expects_continue() const noexcept {
  return impl_->headers_complete &&
         (impl_->phase == Impl::Phase::BodyFixed ||
          impl_->phase == Impl::Phase::ChunkSizeLine) &&
         impl_->req.version == Version{1, 1} &&
         impl_->req.headers.has_token("Expect", "100-continue");
}

const HttpRequest& RequestParser::request() const noexcept {
  return impl_->req;
}

HttpRequest RequestParser::take_request() {
  return std::move(impl_->req);
}

int RequestParser::error_status() const noexcept {
  return impl_->error_status;
}

std::string_view RequestParser::error_message() const noexcept {
  return impl_->error_message;
}

bool RequestParser::has_partial_data() const noexcept {
  return impl_->has_partial_data;
}

void RequestParser::reset() {
  impl_->reset();
}

}  // namespace hs::http
