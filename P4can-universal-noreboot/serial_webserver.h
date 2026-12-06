#pragma once
// SerialWebServer: a minimal HTTP-like request dispatcher over UART0 so the
// existing web_api.h handlers can be reused verbatim in a headless (no C6/WiFi)
// build. Python on the host bridges HTTP <-> this serial protocol.
//
// Serial protocol (ASCII, line + length-prefixed body):
//   request :  "<METHOD> <path>[?<query>]\n"
//   response:  "<code>|<content-type>|<length>\n<length bytes body>\n"
//   METHOD   :  GET or POST
//
#include <Arduino.h>
#include <WebServer.h>   // HTTPMethod, HTTPUpload, UPLOAD_FILE_*, CONTENT_LENGTH_*
#include <WiFi.h>        // WiFiClient (stub for OTA only)
#include <vector>
#include <functional>

class SerialWebServer {
public:
  typedef std::function<void()> THandlerFunction;

  struct Route {
    String uri;
    HTTPMethod method;
    THandlerFunction fn;
    THandlerFunction uploadFn;  // unused in headless
  };

  void on(const String &uri, HTTPMethod method, THandlerFunction fn) {
    _routes.push_back({uri, method, fn, nullptr});
  }
  void on(const String &uri, HTTPMethod method, THandlerFunction fn, THandlerFunction ufn) {
    _routes.push_back({uri, method, fn, ufn});
  }

  void begin() { _started = true; }

  // ---- request access ----------------------------------------------------
  int args() const { return (int)_args.size(); }
  String argName(int i) const {
    return (i >= 0 && i < (int)_args.size()) ? _args[i].first : String();
  }
  String arg(const String &name) const {
    for (const auto &a : _args) if (a.first == name) return a.second;
    return String();
  }
  bool hasArg(const String &name) const {
    for (const auto &a : _args) if (a.first == name) return true;
    return false;
  }
  // 串口桥不传 HTTP 头/方法细节，但 web_api 会引用这些接口
  HTTPMethod method() const { return _method; }
  String uri() const { return _path; }
  String header(const String &name) const {
    for (const auto &h : _reqHeaders) if (h.first == name) return h.second;
    return String();
  }
  void collectHeaders(const char *keys[], int count) { (void)keys; (void)count; }
  void onNotFound(THandlerFunction fn) { _notFound = fn; }

  // ---- response ----------------------------------------------------------
  void send(int code, const String &type, const String &content) {
    _begin(code, type);
    _body += content;
  }
  void send(int code, const String &type, const char *content) {
    _begin(code, type);
    if (content) _body += content;
  }
  void send_P(int code, const String &type, const char *content, size_t len) {
    _begin(code, type);
    if (content && len) {
      char buf[192];
      size_t off = 0;
      while (off < len) {
        size_t n = len - off;
        if (n > sizeof(buf) - 1) n = sizeof(buf) - 1;
        memcpy_P(buf, content + off, n);
        buf[n] = 0;
        _body += buf;
        off += n;
      }
    }
  }
  void sendContent(const String &content) { _body += content; }
  void sendContent(const char *content, size_t len) {
    if (content && len) _body.concat(content, len);
  }
  void sendHeader(const String &name, const String &value, bool first = false) {
    (void)name; (void)value; (void)first;  // host sets HTTP headers; ignore
  }
  void setContentLength(size_t len) { (void)len; }

  // Web handlers may send a response and then immediately reboot. TCP WebServer
  // flushes that response before the reboot; the serial adapter must do the same.
  void flushResponse() { _flush(); }

  HTTPUpload &upload() { return _upload; }
  WiFiClient &client() { return _client; }

  // ---- main loop entry ----------------------------------------------------
  // Call repeatedly. Reads bytes from Serial0, accumulates a line, and
  // dispatches it once a full request line arrives.
  void handleClient() {
    while (Serial0.available()) {
      char c = (char)Serial0.read();
      if (c == '\n' || c == '\r') {
        if (_lineBuf.length()) {
          String req = _lineBuf;
          _lineBuf = "";
          _dispatch(req);
          return;
        }
        continue;
      }
      if (_lineBuf.length() < 512) _lineBuf += c;
    }
  }

private:
  std::vector<Route> _routes;
  std::vector<std::pair<String, String>> _args;
  String _path, _query;
  HTTPMethod _method = HTTP_ANY;
  String _body, _ctype;
  String _lineBuf;
  int _code = 200;
  bool _responded = false;
  bool _started = false;
  HTTPUpload _upload;
  WiFiClient _client;
  THandlerFunction _notFound = nullptr;
  std::vector<std::pair<String, String>> _reqHeaders;

  void _begin(int code, const String &type) {
    _code = code;
    _ctype = type;
    _responded = true;
  }

  static std::vector<std::pair<String, String>> _parseQuery(const String &q) {
    std::vector<std::pair<String, String>> out;
    if (!q.length()) return out;
    int start = 0;
    while (start <= (int)q.length()) {
      int amp = q.indexOf('&', start);
      if (amp < 0) amp = q.length();
      String pair = q.substring(start, amp);
      int eq = pair.indexOf('=');
      String k = eq >= 0 ? pair.substring(0, eq) : pair;
      String v = eq >= 0 ? pair.substring(eq + 1) : String();
      out.push_back({_urlDecode(k), _urlDecode(v)});
      start = amp + 1;
    }
    return out;
  }

  static String _urlDecode(const String &s) {
    String r;
    r.reserve(s.length());
    for (size_t i = 0; i < s.length(); ++i) {
      char c = s[i];
      if (c == '+') { r += ' '; }
      else if (c == '%' && i + 2 < s.length()) {
        char h = s[i + 1], l = s[i + 2];
        auto hex = [](char x) -> int {
          if (x >= '0' && x <= '9') return x - '0';
          if (x >= 'a' && x <= 'f') return x - 'a' + 10;
          if (x >= 'A' && x <= 'F') return x - 'A' + 10;
          return -1;
        };
        int hi = hex(h), lo = hex(l);
        if (hi >= 0 && lo >= 0) { r += (char)((hi << 4) | lo); i += 2; }
        else r += c;
      } else { r += c; }
    }
    return r;
  }

  bool _parseRequest(const String &line) {
    int sp = line.indexOf(' ');
    if (sp <= 0) return false;
    String m = line.substring(0, sp);
    String target = line.substring(sp + 1);
    _method = (m == "POST") ? HTTP_POST : HTTP_GET;
    int qpos = target.indexOf('?');
    if (qpos >= 0) {
      _path = target.substring(0, qpos);
      _query = target.substring(qpos + 1);
    } else {
      _path = target;
      _query = "";
    }
    return true;
  }

  void _dispatch(const String &line) {
    if (!_parseRequest(line)) return;
    for (const auto &r : _routes) {
      if (r.uri == _path && (r.method == _method || r.method == HTTP_ANY)) {
        _args = _parseQuery(_query);
        _body = "";
        _code = 200;
        _ctype = "application/json";
        _responded = false;
        if (r.fn) r.fn();
        if (!_responded) send(200, "application/json", "{}");
        _flush();
        return;
      }
    }
    if (_notFound) {
      _args = _parseQuery(_query);
      _body = ""; _code = 200; _ctype = "application/json"; _responded = false;
      _notFound();
      if (!_responded) send(200, "application/json", "{}");
      _flush();
      return;
    }
    _body = "{\"ok\":false,\"error\":\"not found\"}";
    _code = 404;
    _ctype = "application/json";
    _flush();
  }

  void _flush() {
    if (!_started) return;
    Serial0.printf("%d|%s|%u\n", _code, _ctype.c_str(), (unsigned)_body.length());
    Serial0.print(_body);
    Serial0.print('\n');
    Serial0.flush();
  }
};