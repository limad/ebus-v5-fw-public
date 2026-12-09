// SPDX-License-Identifier: GPL-3.0-or-later
// Codec niveau 1 contre ebusd 26.1 : tous les vecteurs de
// test/vectors/ebusd.json (produits par tools/gen_vectors.sh sur la box)
// et des cas cibles verifies a la main avec « ebusctl decode/encode ».
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <new>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "codec/codec.hpp"

using namespace codec;

// Compteur d'allocations : decode/encode ne doivent jamais allouer.
static size_t g_allocs = 0;
void* operator new(std::size_t n) {
  g_allocs++;
  void* p = std::malloc(n ? n : 1);
  if (!p) std::abort();
  return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

// ---------------------------------------------------------------------------
// Lecteur JSON minimal (suffisant pour ebusd.json).
struct Json {
  enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
  bool b = false;
  double n = 0;
  std::string s;
  std::vector<Json> a;
  std::vector<std::pair<std::string, Json>> o;
  const Json& operator[](const char* k) const {
    static const Json none;
    for (const auto& kv : o) {
      if (kv.first == k) return kv.second;
    }
    return none;
  }
};

struct JsonParser {
  const std::string& src;
  size_t i = 0;
  explicit JsonParser(const std::string& s) : src(s) {}
  void ws() {
    while (i < src.size() && std::strchr(" \t\r\n", src[i])) i++;
  }
  bool lit(const char* w) {
    size_t n = std::strlen(w);
    if (src.compare(i, n, w) == 0) {
      i += n;
      return true;
    }
    return false;
  }
  static void utf8(std::string* out, unsigned cp) {
    if (cp < 0x80) {
      *out += static_cast<char>(cp);
    } else if (cp < 0x800) {
      *out += static_cast<char>(0xc0 | (cp >> 6));
      *out += static_cast<char>(0x80 | (cp & 0x3f));
    } else {
      *out += static_cast<char>(0xe0 | (cp >> 12));
      *out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
      *out += static_cast<char>(0x80 | (cp & 0x3f));
    }
  }
  std::string str() {
    std::string r;
    i++;  // "
    while (i < src.size() && src[i] != '"') {
      char c = src[i++];
      if (c != '\\') {
        r += c;
        continue;
      }
      char e = src[i++];
      switch (e) {
        case 'n': r += '\n'; break;
        case 't': r += '\t'; break;
        case 'r': r += '\r'; break;
        case 'b': r += '\b'; break;
        case 'f': r += '\f'; break;
        case 'u':
          utf8(&r, static_cast<unsigned>(std::stoul(src.substr(i, 4), nullptr, 16)));
          i += 4;
          break;
        default: r += e; break;
      }
    }
    i++;  // "
    return r;
  }
  Json value() {
    ws();
    Json j;
    if (i >= src.size()) return j;
    char c = src[i];
    if (c == '{') {
      j.t = Json::Obj;
      i++;
      ws();
      if (src[i] == '}') {
        i++;
        return j;
      }
      for (;;) {
        ws();
        std::string k = str();
        ws();
        i++;  // :
        j.o.emplace_back(k, value());
        ws();
        if (src[i++] == '}') break;
      }
    } else if (c == '[') {
      j.t = Json::Arr;
      i++;
      ws();
      if (src[i] == ']') {
        i++;
        return j;
      }
      for (;;) {
        j.a.push_back(value());
        ws();
        if (src[i++] == ']') break;
      }
    } else if (c == '"') {
      j.t = Json::Str;
      j.s = str();
    } else if (lit("true")) {
      j.t = Json::Bool;
      j.b = true;
    } else if (lit("false")) {
      j.t = Json::Bool;
    } else if (lit("null")) {
      j.t = Json::Null;
    } else {
      j.t = Json::Num;
      size_t used = 0;
      j.n = std::stod(src.substr(i), &used);
      i += used;
    }
    return j;
  }
};

Json load_vectors() {
  std::ifstream f(std::string(VECTORS_DIR) + "/ebusd.json");
  REQUIRE(f.good());
  std::stringstream ss;
  ss << f.rdbuf();
  const std::string text = ss.str();
  JsonParser p(text);
  return p.value();
}

// ---------------------------------------------------------------------------
// Definition au format ebusctl : « TYPE[:len][;TYPE...][,diviseur|valeurs] ».
// Comme ebusd (DataField::create), la premiere virgule separe la colonne
// des types (separes par « ; ») de la colonne diviseur/valeurs, dont les
// « ; » separent les paires valeur=nom ; diviseur et liste s'appliquent a
// chaque type de la colonne.
struct Def {
  std::vector<Field> fields;
  std::deque<std::string> names;  // adresses stables
  std::vector<ValueName> values;
  bool ok = true;
  Def() = default;
  Def(const Def&) = delete;
  Def& operator=(const Def&) = delete;
};

std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(' ');
  size_t b = s.find_last_not_of(' ');
  return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> r;
  std::string cur;
  for (char c : s) {
    if (c == sep) {
      r.push_back(cur);
      cur.clear();
    } else {
      cur += c;
    }
  }
  r.push_back(cur);
  return r;
}

bool type_of(const std::string& name, Type* t) {
  static const std::pair<const char*, Type> kTypes[] = {
      {"UCH", Type::UCH}, {"D1C", Type::D1C}, {"D2B", Type::D2B},
      {"D2C", Type::D2C}, {"FLT", Type::FLT}, {"EXP", Type::EXP},
      {"SIN", Type::SIN}, {"UIN", Type::UIN}, {"UIR", Type::UIR},
      {"ULG", Type::ULG}, {"BI0", Type::BI0}, {"BI1", Type::BI1},
      {"BI2", Type::BI2}, {"BI3", Type::BI3}, {"BI4", Type::BI4},
      {"BI5", Type::BI5}, {"BI6", Type::BI6}, {"BI7", Type::BI7},
      {"BDA", Type::BDA}, {"HDA", Type::HDA}, {"BTI", Type::BTI},
      {"VTI", Type::VTI}, {"HEX", Type::HEX}, {"IGN", Type::IGN},
  };
  for (const auto& kv : kTypes) {
    if (name == kv.first) {
      *t = kv.second;
      return true;
    }
  }
  return false;
}

void parse_def(const std::string& def, bool master, Def* d) {
  const size_t comma = def.find(',');
  const std::string types = def.substr(0, comma);
  std::string dv = comma == std::string::npos ? "" : def.substr(comma + 1);
  dv = dv.substr(0, dv.find(','));  // unite, commentaire : ignores
  int32_t divisor = 0;
  if (dv.find('=') != std::string::npos) {
    for (const std::string& pair : split(dv, ';')) {
      const size_t eq = pair.find('=');
      d->names.push_back(trim(pair.substr(eq + 1)));
      d->values.push_back(
          {static_cast<uint32_t>(std::stoul(trim(pair.substr(0, eq)), nullptr, 0)),
           d->names.back().c_str()});
    }
  } else if (!trim(dv).empty()) {
    divisor = static_cast<int32_t>(std::stol(dv));
  }
  for (std::string tok : split(types, ';')) {
    tok = trim(tok);
    Field f;
    std::string name = tok;
    unsigned len = 0;
    const size_t colon = tok.find(':');
    if (colon != std::string::npos) {
      name = tok.substr(0, colon);
      len = static_cast<unsigned>(std::stoul(tok.substr(colon + 1)));
    }
    if (!type_of(name, &f.type)) {
      d->ok = false;
      return;
    }
    if (f.type == Type::BDA && len == 3) {
      f.type = Type::BDA3;
      len = 0;
    } else if (f.type == Type::HDA && len == 3) {
      f.type = Type::HDA3;
      len = 0;
    }
    f.length = static_cast<uint8_t>(len);
    f.divisor = divisor;
    f.values = d->values.empty() ? nullptr : d->values.data();
    f.value_count = static_cast<uint8_t>(d->values.size());
    f.master = master;
    d->fields.push_back(f);
  }
}

std::vector<uint8_t> unhex(const std::string& h) {
  std::vector<uint8_t> r;
  for (size_t i = 0; i + 1 < h.size(); i += 2) {
    r.push_back(static_cast<uint8_t>(std::stoul(h.substr(i, 2), nullptr, 16)));
  }
  return r;
}

std::string tohex(const uint8_t* p, size_t n) {
  std::string s;
  char b[3];
  for (size_t i = 0; i < n; i++) {
    std::snprintf(b, sizeof b, "%02x", p[i]);
    s += b;
  }
  return s;
}

// Sortie texte d'ebusctl decode.
std::string run_decode(const std::string& def, const std::string& hex,
                       bool master = false, bool numeric = false) {
  Def d;
  parse_def(def, master, &d);
  if (!d.ok) return "<definition non geree>";
  const std::vector<uint8_t> data = unhex(hex);
  char text[256];
  decode_text(d.fields.data(), d.fields.size(), master, data.data(),
              data.size(), numeric, text, sizeof text);
  return text;
}

// Sortie texte d'ebusctl encode.
std::string run_encode(const std::string& def, const std::string& value,
                       bool master = false) {
  Def d;
  parse_def(def, master, &d);
  if (!d.ok) return "<definition non geree>";
  uint8_t out[32];
  size_t used = 0;
  Result r = encode_text(d.fields.data(), d.fields.size(), master,
                         value.c_str(), out, sizeof out, &used);
  if (r != Result::Ok) return result_text(r);
  if (used == 0) return result_text(r);
  return tohex(out, used);
}

}  // namespace

// ---------------------------------------------------------------------------

TEST_CASE("vecteurs ebusd 26.1 : decode", "[codec][vectors]") {
  const Json doc = load_vectors();
  const Json& vec = doc["decode"];
  REQUIRE(vec.t == Json::Arr);
  REQUIRE(vec.a.size() >= 90);
  size_t bad = 0;
  for (const Json& v : vec.a) {
    const std::string def = v["def"].s;
    const std::string hex = v["hex"].s;
    const std::string want = v["out"].s;
    const std::string got =
        run_decode(def, hex, v["master"].b, v["numeric"].b);
    INFO("decode " << (v["numeric"].b ? "-n " : "") << def << " " << hex);
    CHECK(got == want);
    if (got != want) bad++;
  }
  CHECK(bad == 0);
}

TEST_CASE("vecteurs ebusd 26.1 : encode", "[codec][vectors]") {
  const Json doc = load_vectors();
  const Json& vec = doc["encode"];
  REQUIRE(vec.t == Json::Arr);
  REQUIRE(vec.a.size() >= 40);
  size_t bad = 0;
  for (const Json& v : vec.a) {
    const std::string def = v["def"].s;
    const std::string value = v["value"].s;
    const std::string want = v["out"].s;
    const std::string got = run_encode(def, value, v["master"].b);
    INFO("encode " << (v["master"].b ? "-m " : "") << def << " '" << value
                   << "'");
    CHECK(got == want);
    if (got != want) bad++;
  }
  CHECK(bad == 0);
}

// Cas limites verifies sur la box le 2026-12-09 avec « ebusctl decode » et
// « ebusctl encode » (ebusd 26.1, calculs locaux, rien n'est emis).
TEST_CASE("cas limites releves sur ebusd 26.1", "[codec][box]") {
  struct Case {
    bool enc;
    const char* def;
    const char* arg;
    const char* out;
  };
  static const Case kCases[] = {
      {true, "ULG", "4294967296", "00000000"},  // strtoul 64 bits tronque
      {true, "ULG", "-2", "feffffff"},
      {true, "BDA", "-.-.-", "ffff00ff"},
      {true, "BDA", "09.12.-", "091200ff"},
      {true, "BDA", "-.12.2026", "ff120426"},
      {false, "UCH;EXP;UCH", "050000807f07", "5;;7"},
      {false, "EXP;UCH", "0000807f07", "7"},
      {true, "UCH", "5.7", "05"},
      {false, "BI7:1", "01", "ERR: element not found"},
      {true, "HEX:2", "0", "ERR: invalid numeric argument"},
      {true, "HEX:2", "01", "0100"},
      {true, "UCH", "0x10", "10"},
      {true, "UCH", "010", "08"},
      {true, "D1C", "-0.1", "00"},
      {true, "UCH,0=auto;1=off;2=water", "7", "ERR: element not found"},
      {true, "EXP", "1e39", "empty"},
      {false, "ULG,-10", "ffffff00", "1.67772e+08"},
      {false, "EXP,10", "0000803f", "0.1000000"},
      {false, "IGN:1", "00", "empty"},
      {true, "UCH", "1;2", "ERR: invalid numeric argument"},
      {true, "UCH;UCH", "1", "ERR: end of input reached"},
      {false, "BDA", "ff120326", "-.12.2026"},
      {false, "BDA", "09ff03ff", "09.-.-"},
      {false, "BI0:8", "01", "ERR: argument value out of valid range"},
      {false, "D1C,-10", "01", "ERR: invalid argument"},
      {false, "BDA", "00120326", "-.12.2026"},
      {false, "HDA", "0c0c0364", "12.12.2100"},
      {false, "BDA", "09120399", "09.12.2099"},
      {true, "HEX:3", "+1 02", "010200"},
      {true, "HEX:2", "1 02", "ERR: invalid numeric argument"},
      {true, "BI0;BI0", "1;1", "0101"},
      {false, "BI1;BI0", "03", "1;1"},
      {true, "BI1;BI0", "1;1", "03"},
      {true, "BI0", "-", "ERR: invalid numeric argument"},
      {true, "BI0,0=off;1=on", "-", "00"},
      {false, "BI0,0=off;1=on", "00", "off"},
      {false, "BI0,1=on", "00", "-"},
      {true, "SIN", "-32768", "ERR: argument value out of valid range"},
      {true, "SIN", "0x7fff", "ff7f"},
      {true, "UIN,10", "6553.4", "feff"},
      {true, "UIN,10", "6553.5", "ERR: argument value out of valid range"},
      {true, "UCH;UCH", "1;", "ERR: end of input reached"},
      {false, "UCH;UCH", "01", "ERR: invalid position"},
      {true, "BTI", "24:01:00", "ERR: argument value out of valid range"},
      {true, "BTI", "24:00:00", "000024"},
      {false, "BTI", "000024", "24:00:00"},
      {true, "VTI", "-:30:12", "0c1e63"},
      {true, "EXP", "0.3", "9a99993e"},
      {false, "EXP", "9a99993e", "0.3"},
      {false, "EXP", "0000007f", "ERR: argument value out of valid range"},
      {true, "ULG", "  12", "0c000000"},
      {true, "UCH", "12 ", "ERR: invalid numeric argument"},
      {false, "UCH,2=a;2=b", "02", "b"},
      {true, "UCH,1=a;2=a", "a", "01"},
      {false, "HEX:2;UCH", "0a0b0c", "0a 0b;12"},
  };
  for (const Case& c : kCases) {
    INFO((c.enc ? "encode " : "decode ") << c.def << " '" << c.arg << "'");
    CHECK((c.enc ? run_encode(c.def, c.arg) : run_decode(c.def, c.arg)) ==
          c.out);
  }
}

TEST_CASE("plusieurs BIx dans le meme octet", "[codec]") {
  const Field f[] = {{Type::UCH}, {Type::BI0}, {Type::BI1}, {Type::BI3, 2},
                     {Type::BI5}, {Type::UCH}};
  const uint8_t data[] = {0x0a, 0x3b, 0x02};  // 0011 1011
  Value v[6];
  REQUIRE(decode(f, 6, false, data, sizeof data, v) == Result::Ok);
  CHECK(v[1].raw == 1);
  CHECK(v[2].raw == 1);
  CHECK(v[3].raw == 3);  // bits 3-4
  CHECK(v[4].raw == 1);
  CHECK(v[5].raw == 2);  // octet suivant
  for (int i = 0; i < 6; i++) CHECK(v[i].kind == Kind::Number);

  const char* in[] = {"10", "1", "1", "3", "1", "2"};
  uint8_t out[8];
  size_t used = 0;
  REQUIRE(encode(f, 6, false, in, out, sizeof out, &used) == Result::Ok);
  CHECK(tohex(out, used) == "0a3b02");

  // meme premier bit que le champ precedent : nouvel octet
  CHECK(run_decode("BI0;BI0", "0100") == "1;0");
  // BI6:2 atteint le bit 7 : le champ bits suivant change d'octet
  CHECK(run_decode("BI6:2;BI0", "c001") == "3;1");
  // bit hors plage a l'encodage
  CHECK(run_encode("BI0:2", "4") == "ERR: argument value out of valid range");
}

TEST_CASE("diviseur negatif, diviseur combine", "[codec]") {
  CHECK(run_decode("UIN,-10", "1400") == "200");
  CHECK(run_encode("UIN,-10", "205") == "1500");  // round(20.5) = 21
  CHECK(run_encode("UIN,-10", "200") == "1400");
  CHECK(run_decode("SIN,-2", "feff") == "-4");
  CHECK(run_decode("D2C,10", "1001") == "1.700");  // 16*10 = 160
  CHECK(run_decode("D1C,-10", "01") == "ERR: invalid argument");
  Field f{Type::UIN, 0, -10};
  const uint8_t data[] = {0x14, 0x00};
  Value v;
  REQUIRE(decode(&f, 1, false, data, 2, &v) == Result::Ok);
  CHECK(v.number == 200.0);
}

TEST_CASE("UIR contre UIN", "[codec]") {
  CHECK(run_decode("UIN", "0102") == "513");
  CHECK(run_decode("UIR", "0102") == "258");
  CHECK(run_encode("UIN", "258") == "0201");
  CHECK(run_encode("UIR", "258") == "0102");
}

TEST_CASE("valeurs de remplacement", "[codec]") {
  struct R {
    Type t;
    const char* hex;
  };
  const R kRepl[] = {{Type::UCH, "ff"},       {Type::D1C, "ff"},
                     {Type::UIN, "ffff"},     {Type::UIR, "ffff"},
                     {Type::SIN, "0080"},     {Type::D2B, "0080"},
                     {Type::D2C, "0080"},     {Type::FLT, "0080"},
                     {Type::ULG, "ffffffff"}, {Type::EXP, "0000c07f"}};
  for (const R& r : kRepl) {
    Field f{r.t};
    const std::vector<uint8_t> d = unhex(r.hex);
    Value v;
    INFO(r.hex);
    REQUIRE(decode(&f, 1, false, d.data(), d.size(), &v) == Result::Ok);
    CHECK(v.kind == Kind::Absent);
    CHECK(std::string(v.text) == "-");
  }
  // EXP infini : ni valeur ni remplacement, ebusd repond « empty »
  Field e{Type::EXP};
  const uint8_t inf[] = {0x00, 0x00, 0x80, 0x7f};
  Value v;
  CHECK(decode(&e, 1, false, inf, 4, &v) == Result::Empty);
  CHECK(v.kind == Kind::Empty);
  // « - » a l'encodage
  CHECK(run_encode("UIN", "-") == "ffff");
  CHECK(run_encode("SIN", "-") == "0080");
  CHECK(run_encode("ULG", "-") == "ffffffff");
  CHECK(run_encode("EXP", "-") == "0000c07f");
  CHECK(run_encode("VTI", "-:-:-") == "636363");
}

TEST_CASE("BCD invalide refuse", "[codec]") {
  CHECK(run_decode("BDA", "0a120326") == "ERR: argument value out of valid range");
  CHECK(run_decode("BDA", "091a0326") == "ERR: argument value out of valid range");
  CHECK(run_decode("BTI", "0a0000") == "ERR: argument value out of valid range");
  CHECK(run_decode("HDA", "090d031a") == "ERR: argument value out of valid range");
  CHECK(run_encode("BDA", "32.12.2026") == "ERR: argument value out of valid range");
  CHECK(run_encode("BTI", "12:60:00") == "ERR: argument value out of valid range");
}

TEST_CASE("HEX:n et IGN:n", "[codec]") {
  CHECK(run_decode("HEX:3", "010203") == "01 02 03");
  CHECK(run_encode("HEX:3", "01") == "010000");  // complete par 00
  CHECK(run_encode("HEX:3", "01 02 03 04") == "010203");
  CHECK(run_encode("HEX:1", "zz") == "ERR: invalid numeric argument");
  CHECK(run_decode("IGN:2;UCH", "aabb05") == "5");
  CHECK(run_encode("IGN:2;UCH", "5") == "000005");
  CHECK(run_decode("IGN:2;UCH", "aabb") == "ERR: invalid position");
  Field big{Type::HEX, 25};
  CHECK(check(big) == Result::OutOfRange);
  Field div{Type::HEX, 2, 10};
  CHECK(check(div) == Result::InvalidArg);
}

TEST_CASE("listes de valeurs", "[codec]") {
  static const ValueName kModes[] = {{0, "auto"}, {1, "off"}, {2, "water"}};
  Field f{Type::UCH, 0, 0, kModes, 3};
  Value v;
  uint8_t d = 0x01;
  REQUIRE(decode(&f, 1, false, &d, 1, &v) == Result::Ok);
  CHECK(v.kind == Kind::Text);
  CHECK(v.named);
  CHECK(v.raw == 1);
  CHECK(std::string(v.text) == "off");
  d = 0x05;  // inconnu : nombre brut
  REQUIRE(decode(&f, 1, false, &d, 1, &v) == Result::Ok);
  CHECK(v.kind == Kind::Number);
  CHECK(std::string(v.text) == "5");
  char text[32];
  d = 0x02;
  decode_text(&f, 1, false, &d, 1, true, text, sizeof text);
  CHECK(std::string(text) == "2");
  CHECK(run_encode("UCH,0=auto;1=off;2=water", "water") == "02");
  CHECK(run_encode("UCH,0=auto;1=off;2=water", "eau") ==
        "ERR: invalid numeric argument");
  CHECK(run_encode("UCH,0=auto;1=off;2=water", "9") == "ERR: element not found");
  static const ValueName kBad[] = {{255, "x"}};
  Field bad{Type::UCH, 0, 0, kBad, 1};
  CHECK(check(bad) == Result::OutOfRange);
}

TEST_CASE("arrondis et plages", "[codec]") {
  CHECK(run_encode("D1C", "61.3") == "7b");  // round(122.6) = 123
  CHECK(run_encode("D1C", "61.2") == "7a");
  CHECK(run_encode("D1C", "100.5") == "ERR: argument value out of valid range");
  CHECK(run_encode("D1C", "abc") == "ERR: invalid numeric argument");
  CHECK(run_encode("D2B", "128") == "ERR: argument value out of valid range");
  CHECK(run_encode("UCH", "254") == "fe");
  CHECK(run_encode("FLT", "32.767") == "ff7f");
  CHECK(run_decode("D1C", "c9") == "ERR: argument value out of valid range");
}

TEST_CASE("validation des definitions", "[codec]") {
  CHECK(check(Field{Type::BI7, 1}) == Result::NotFound);
  CHECK(check(Field{Type::BI6, 3}) == Result::OutOfRange);
  CHECK(check(Field{Type::BI1, 7}) == Result::Ok);
  CHECK(check(Field{Type::BI0, 8}) == Result::OutOfRange);
  CHECK(check(Field{Type::UCH, 1}) == Result::NotFound);
  CHECK(check(Field{Type::BDA, 4}) == Result::Ok);
  CHECK(check(Field{Type::BTI, 0, 10}) == Result::InvalidArg);
  CHECK(check(Field{Type::UCH, 0, 2000000000}) == Result::OutOfRange);
}

TEST_CASE("SetMode B510 00 : valeurs par champ", "[codec]") {
  Def d;
  parse_def("UCH;D1C;D1C;UCH;IGN;BI0;BI1;BI2;IGN;BI0;BI1;BI2", true, &d);
  REQUIRE(d.fields.size() == 12);
  const uint8_t data[] = {0x00, 0x7b, 0x6e, 0xff, 0x00, 0x06, 0x00, 0x00};
  Value v[12];
  REQUIRE(decode(d.fields.data(), 12, true, data, sizeof data, v) == Result::Ok);
  CHECK(v[1].number == 61.5);
  CHECK(v[2].number == 55.0);
  CHECK(v[3].kind == Kind::Absent);
  CHECK(v[4].kind == Kind::Skipped);
  CHECK(v[6].raw == 1);
  CHECK(v[7].raw == 1);
  // donnees maitre : rien cote esclave
  CHECK(decode(d.fields.data(), 12, false, data, sizeof data, v) == Result::Empty);
  char text[64];
  decode_text(d.fields.data(), 12, true, data, sizeof data, false, text,
              sizeof text);
  CHECK(std::string(text) == "0;61.5;55.0;-;0;1;1;0;0;0");
}

TEST_CASE("aucune allocation dans decode/encode", "[codec]") {
  Def d;
  parse_def("UCH;D1C;D2C;EXP;BDA;BTI;HEX:3;BI0;BI1;ULG", false, &d);
  const std::vector<uint8_t> data =
      unhex("057b10010000803f09120326563412010203030000ff00");
  std::vector<Value> v(d.fields.size());
  char text[160];
  uint8_t out[32];
  size_t used = 0;
  const size_t before = g_allocs;
  const Result r1 = decode(d.fields.data(), d.fields.size(), false,
                           data.data(), data.size(), v.data());
  const Result r2 = decode_text(d.fields.data(), d.fields.size(), false,
                                data.data(), data.size(), false, text,
                                sizeof text);
  const Result r3 = encode_text(d.fields.data(), d.fields.size(), false,
                                "5;61.5;17;1;09.12.2026;12:34:56;01 02 03;1;1;-",
                                out, sizeof out, &used);
  const size_t after = g_allocs;
  CHECK(r1 == Result::Ok);
  CHECK(r2 == Result::Ok);
  CHECK(r3 == Result::Ok);
  CHECK(after == before);
  INFO(text);
  CHECK(std::string(text) ==
        "5;61.5;17.00;1;09.12.2026;12:34:56;01 02 03;1;1;16711680");
}

// Revue Gemini (12) : ces sorties semblaient fausses ; ebusd 26.1 donne les
// memes (« ebusctl encode », box, 2026-12-09). Le codec reste fidele a ebusd.
TEST_CASE("dates et heures limites identiques a ebusd", "[codec][box][gemini]") {
  CHECK(run_encode("BDA", "-.-.-") == "ffff00ff");
  CHECK(run_encode("BDA", "09.12.2026") == "09120326");
  CHECK(run_encode("BDA", "09.-.2026") == "09ff0526");
  CHECK(run_encode("BTI", "24:00:30") == "300024");
  CHECK(run_encode("VTI", "24:00:30") == "1e0018");
}
