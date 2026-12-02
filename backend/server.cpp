// ============================================================
//  ReliefNet - Disaster Relief Coordination (C++ backend)
//  * Zero external dependencies: plain sockets + standard library
//  * Built-in persistent DATABASE  ->  data/reliefnet.db
//  * Authentication: accounts (user / volunteer / admin), salted+iterated
//    SHA-256 password hashes, expiring session tokens, role-based access
//      - every change is saved atomically (write temp file, then swap)
//      - data survives restarts; seed data is only used the first time
//  * Serves the website from ./public and exposes a JSON REST API
//
//  Core C++ feature: allocateSupplies()
//  Distributes Food, Blankets and First-Aid kits to affected areas
//  according to area-level needs, severity and available inventory.
// ============================================================
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>
#include <sys/stat.h>

#ifdef _WIN32
  #ifndef _WIN32_WINNT
    #define _WIN32_WINNT 0x0601
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <direct.h>
  typedef SOCKET sock_t;
  #define CLOSESOCK closesocket
  #define MKDIR(p) _mkdir(p)
  #ifdef _MSC_VER
    #pragma comment(lib, "ws2_32.lib")
  #endif
#else
  #include <arpa/inet.h>
  #include <csignal>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <sys/time.h>
  #include <unistd.h>
  typedef int sock_t;
  #define INVALID_SOCKET (-1)
  #define CLOSESOCK close
  #define MKDIR(p) mkdir(p, 0755)
#endif

using namespace std;

// ---------------------------------------------------------------- data model
static int PORT = 8080;
static const char* ITEMS[3] = {"Food", "Blankets", "First-Aid"};
static const vector<string> TYPES  = {"Flood", "Wildfire", "Cyclone", "Earthquake", "Landslide"};
static const vector<string> LEVELS = {"Critical", "High", "Medium", "Low"};

struct Area {
    int id;
    string name, type;
    int severity;            // 1 (low) .. 5 (catastrophic)
    int population;
    int need[3];             // food, blankets, first-aid
    int got[3];              // already delivered
};
struct Alert    { int id; string title, type, level, message, time; };
struct User     { int id; string name, email, role, salt, hash, phone, skill, area, status; bool active; string created, lastLogin; };
struct Request  { int id; string area, item; int qty; string note, status, time; int userId; string by; };
struct Donation { int id, userId; string by, item; int qty; string note, time; };
struct Run      { int id; string time; int food, blankets, aid, total; };
struct Act      { int id; string time, who, role, action; };

static vector<Area> areas;
static vector<Alert> alerts;
static vector<User> users;
static vector<Request> requests;
static vector<Donation> donations;
static vector<Run> history;
static vector<Act> acts;
static int inventory[3] = {2000, 900, 250};
static int nextArea = 1, nextAlert = 1, nextUser = 1, nextReq = 1, nextRun = 1, nextDon = 1, nextAct = 1;
static string webRoot = "public";
static string dbDir = "data", dbFile = "data/reliefnet.db";
static string lastAllocationJson = "{\"results\":[]}";

// The special administrator account (created automatically the first time the server runs)
static const char* ADMIN_EMAIL = "admin@reliefnet.com";
static const char* ADMIN_PASS  = "Relief@Admin#2026";

// ---------------------------------------------------------------- helpers
static string nowStr() {
    time_t t = time(nullptr);
    char b[40];
    strftime(b, sizeof b, "%d %b %Y, %H:%M", localtime(&t));
    return b;
}
static string trim(const string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}
static string esc(const string& s) {
    string o;
    for (unsigned char c : s) {
        switch (c) {
            case '"':  o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n";  break;
            case '\r': break;
            default:   o += (c < 0x20) ? ' ' : (char)c;
        }
    }
    return o;
}
static void appendUtf8(string& o, unsigned cp) {
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
    else { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
}

// Small flat-JSON object reader: {"key":"text","n":5}  ->  map<key,value>
static map<string, string> parseJson(const string& b) {
    map<string, string> m;
    size_t i = 0, n = b.size();
    auto ws = [&] { while (i < n && isspace((unsigned char)b[i])) i++; };
    auto str = [&](string& o) -> bool {
        if (i >= n || b[i] != '"') return false;
        i++;
        while (i < n && b[i] != '"') {
            if (b[i] == '\\' && i + 1 < n) {
                i++;
                switch (b[i]) {
                    case 'n': o += '\n'; break;
                    case 't': o += ' ';  break;
                    case 'r': break;
                    case 'u': if (i + 4 < n) { appendUtf8(o, (unsigned)strtoul(b.substr(i + 1, 4).c_str(), nullptr, 16)); i += 4; } break;
                    default:  o += b[i];
                }
            } else o += b[i];
            i++;
        }
        if (i >= n) return false;
        i++;
        return true;
    };
    ws();
    if (i >= n || b[i] != '{') return m;
    i++;
    while (true) {
        ws();
        if (i >= n || b[i] == '}') break;
        string k, v;
        if (!str(k)) break;
        ws();
        if (i >= n || b[i] != ':') break;
        i++; ws();
        if (i < n && b[i] == '"') { if (!str(v)) break; }
        else while (i < n && b[i] != ',' && b[i] != '}' && !isspace((unsigned char)b[i])) v += b[i++];
        m[k] = v;
        ws();
        if (i < n && b[i] == ',') i++;
    }
    return m;
}
typedef map<string, string> Body;
static string S(const Body& m, const string& k) { auto it = m.find(k); return it == m.end() ? "" : trim(it->second); }
static long long N(const Body& m, const string& k, long long def = 0) {
    string s = S(m, k);
    if (s.empty()) return def;
    char* end = nullptr;
    long long v = strtoll(s.c_str(), &end, 10);
    return (end == s.c_str()) ? def : v;
}
static bool oneOf(const string& v, const vector<string>& list) { return find(list.begin(), list.end(), v) != list.end(); }

static int itemIndex(string s) {
    transform(s.begin(), s.end(), s.begin(), ::tolower);
    if (s.find("food") != string::npos) return 0;
    if (s.find("blanket") != string::npos) return 1;
    if (s.find("aid") != string::npos) return 2;
    return -1;
}
static int findAreaByName(const string& n) {
    for (size_t i = 0; i < areas.size(); i++) if (areas[i].name == n) return (int)i;
    return -1;
}

// ================================================================ SECURITY
// SHA-256 (no external library) used for salted, iterated password hashing.
static inline uint32_t ror32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
static string sha256bin(const string& msg) {
    static const uint32_t K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
        0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
        0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
        0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    string m = msg;
    uint64_t bits = (uint64_t)msg.size() * 8;
    m += (char)0x80;
    while (m.size() % 64 != 56) m += (char)0;
    for (int i = 7; i >= 0; i--) m += (char)((bits >> (8 * i)) & 0xff);
    for (size_t off = 0; off < m.size(); off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = ((uint32_t)(uint8_t)m[off + 4*i] << 24) | ((uint32_t)(uint8_t)m[off + 4*i + 1] << 16) |
                   ((uint32_t)(uint8_t)m[off + 4*i + 2] << 8) | (uint32_t)(uint8_t)m[off + 4*i + 3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = ror32(w[i-15], 7) ^ ror32(w[i-15], 18) ^ (w[i-15] >> 3);
            uint32_t s1 = ror32(w[i-2], 17) ^ ror32(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = ror32(e,6) ^ ror32(e,11) ^ ror32(e,25), ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = ror32(a,2) ^ ror32(a,13) ^ ror32(a,22), mj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + mj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    string out;
    for (int i = 0; i < 8; i++) for (int s = 24; s >= 0; s -= 8) out += (char)((h[i] >> s) & 0xff);
    return out;
}
static string toHex(const string& bin) {
    static const char* d = "0123456789abcdef";
    string o;
    for (unsigned char c : bin) { o += d[c >> 4]; o += d[c & 15]; }
    return o;
}
static string randomHex(int bytes) {
    static random_device rd;
    static uint64_t ctr = 0;
    string out;
    while ((int)out.size() < bytes * 2) {          // mix several entropy sources (old MinGW random_device is weak)
        string seed = to_string(rd()) + "|" + to_string(chrono::high_resolution_clock::now().time_since_epoch().count())
                    + "|" + to_string(++ctr) + "|" + to_string(rd()) + "|" + to_string((uintptr_t)&out);
        out += toHex(sha256bin(seed));
    }
    return out.substr(0, bytes * 2);
}
static string hashPw(const string& pw, const string& salt) {
    string h = sha256bin(salt + pw);
    for (int i = 0; i < 20000; i++) h = sha256bin(h + salt + pw);
    return toHex(h);
}
static bool sameStr(const string& a, const string& b) {       // constant-time compare
    if (a.size() != b.size()) return false;
    unsigned char d = 0;
    for (size_t i = 0; i < a.size(); i++) d |= (unsigned char)(a[i] ^ b[i]);
    return d == 0;
}
static string lowerStr(string s) { transform(s.begin(), s.end(), s.begin(), ::tolower); return s; }

struct Session { int uid; time_t exp; };
static map<string, Session> sessions;
struct Fail { int n; time_t until; };
static map<string, Fail> fails;                 // login brute-force protection

static User* findUser(int id) { for (auto& u : users) if (u.id == id) return &u; return nullptr; }
static User* findByEmail(const string& e) { for (auto& u : users) if (u.email == e) return &u; return nullptr; }
static User* authUser(const string& tok) {
    if (tok.empty()) return nullptr;
    auto it = sessions.find(tok);
    if (it == sessions.end()) return nullptr;
    time_t now = time(nullptr);
    if (it->second.exp < now) { sessions.erase(it); return nullptr; }
    User* u = findUser(it->second.uid);
    if (!u || !u->active) { sessions.erase(it); return nullptr; }
    it->second.exp = now + 12 * 3600;            // sliding 12-hour session
    return u;
}
static void dropSessions(int uid) {
    for (auto it = sessions.begin(); it != sessions.end();) it = (it->second.uid == uid) ? sessions.erase(it) : next(it);
}
static User makeUser(const string& name, const string& email, const string& role, const string& pw,
                     const string& phone, const string& skill, const string& area) {
    User u;
    u.id = nextUser++; u.name = name; u.email = lowerStr(email); u.role = role;
    u.salt = randomHex(16); u.hash = hashPw(pw, u.salt);
    u.phone = phone; u.skill = skill; u.area = area;
    u.status = (role == "volunteer") ? "Available" : "";
    u.active = true; u.created = nowStr(); u.lastLogin = "";
    return u;
}
static void act(const string& who, const string& role, const string& text) {
    acts.push_back({nextAct++, nowStr(), who, role, text});
    if (acts.size() > 300) acts.erase(acts.begin());
}
static bool validEmail(const string& e) {
    if (e.size() < 5 || e.size() > 120) return false;
    size_t at = e.find('@');
    if (at == string::npos || at == 0 || e.find('@', at + 1) != string::npos) return false;
    size_t dot = e.find('.', at);
    if (dot == string::npos || dot == at + 1 || dot + 1 >= e.size()) return false;
    for (unsigned char c : e) if (c <= 32 || c == '<' || c == '>' || c == '"' || c == ',') return false;
    return true;
}
static string pwProblem(const string& p) {
    if (p.size() < 8) return "Password must be at least 8 characters";
    if (p.size() > 72) return "Password is too long (max 72 characters)";
    bool l = false, d = false;
    for (unsigned char c : p) { if (isalpha(c)) l = true; if (isdigit(c)) d = true; }
    if (!l || !d) return "Password must contain at least one letter and one number";
    return "";
}
static bool validPhone(const string& phone) {
    int digits = 0;
    for (char ch : phone) { if (isdigit((unsigned char)ch)) digits++; else if (!strchr("+-() ", ch)) return false; }
    return digits >= 7 && digits <= 15;
}

// ================================================================ DATABASE
// A tiny embedded database: one text file, one record per line,
// tab-separated fields.  First field = table code:
//   M meta (id counters)  I inventory  A areas  L alerts  U users
//   R requests  D donations  H allocation history  G activity log  X last result
static string fesc(const string& s) {
    string o;
    for (char c : s) {
        if (c == '\\') o += "\\\\";
        else if (c == '\t') o += "\\t";
        else if (c == '\n') o += "\\n";
        else if (c == '\r') {}
        else o += c;
    }
    return o;
}
static string funesc(const string& s) {
    string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            i++;
            o += (s[i] == 't') ? '\t' : (s[i] == 'n') ? '\n' : s[i];
        } else o += s[i];
    }
    return o;
}
static vector<string> splitTab(const string& l) {
    vector<string> f;
    string cur;
    for (char c : l) { if (c == '\t') { f.push_back(funesc(cur)); cur.clear(); } else cur += c; }
    f.push_back(funesc(cur));
    return f;
}

static bool dbSave() {
    string tmp = dbFile + ".tmp";
    {
        ofstream o(tmp, ios::binary | ios::trunc);
        if (!o) { cerr << "DB ERROR: cannot write " << tmp << "\n"; return false; }
        o << "RELIEFNET-DB\t2\n";
        o << "M\t" << nextArea << "\t" << nextAlert << "\t" << nextUser << "\t" << nextReq << "\t" << nextRun << "\t" << nextDon << "\t" << nextAct << "\n";
        o << "I\t" << inventory[0] << "\t" << inventory[1] << "\t" << inventory[2] << "\n";
        for (auto& a : areas)
            o << "A\t" << a.id << "\t" << fesc(a.name) << "\t" << fesc(a.type) << "\t" << a.severity << "\t" << a.population
              << "\t" << a.need[0] << "\t" << a.need[1] << "\t" << a.need[2]
              << "\t" << a.got[0] << "\t" << a.got[1] << "\t" << a.got[2] << "\n";
        for (auto& a : alerts)
            o << "L\t" << a.id << "\t" << fesc(a.title) << "\t" << fesc(a.type) << "\t" << fesc(a.level) << "\t" << fesc(a.message) << "\t" << fesc(a.time) << "\n";
        for (auto& u : users)
            o << "U\t" << u.id << "\t" << fesc(u.name) << "\t" << fesc(u.email) << "\t" << fesc(u.role) << "\t" << u.salt << "\t" << u.hash
              << "\t" << fesc(u.phone) << "\t" << fesc(u.skill) << "\t" << fesc(u.area) << "\t" << fesc(u.status)
              << "\t" << (u.active ? 1 : 0) << "\t" << fesc(u.created) << "\t" << fesc(u.lastLogin) << "\n";
        for (auto& r : requests)
            o << "R\t" << r.id << "\t" << fesc(r.area) << "\t" << fesc(r.item) << "\t" << r.qty << "\t" << fesc(r.note) << "\t" << fesc(r.status)
              << "\t" << fesc(r.time) << "\t" << r.userId << "\t" << fesc(r.by) << "\n";
        for (auto& d : donations)
            o << "D\t" << d.id << "\t" << d.userId << "\t" << fesc(d.by) << "\t" << fesc(d.item) << "\t" << d.qty << "\t" << fesc(d.note) << "\t" << fesc(d.time) << "\n";
        for (auto& h : history)
            o << "H\t" << h.id << "\t" << fesc(h.time) << "\t" << h.food << "\t" << h.blankets << "\t" << h.aid << "\t" << h.total << "\n";
        for (auto& g : acts)
            o << "G\t" << g.id << "\t" << fesc(g.time) << "\t" << fesc(g.who) << "\t" << fesc(g.role) << "\t" << fesc(g.action) << "\n";
        o << "X\t" << fesc(lastAllocationJson) << "\n";
        if (!o) { cerr << "DB ERROR: write failed\n"; return false; }
    }
    remove(dbFile.c_str());                       // needed on Windows (rename can't overwrite)
    if (rename(tmp.c_str(), dbFile.c_str()) != 0) { cerr << "DB ERROR: cannot replace " << dbFile << "\n"; return false; }
    return true;
}

static bool dbLoad() {
    ifstream f(dbFile, ios::binary);
    if (!f) return false;
    string line;
    if (!getline(f, line)) return false;
    { auto hp = splitTab(line); if (hp.size() < 2 || hp[0] != "RELIEFNET-DB" || hp[1] != "2") return false; }
    areas.clear(); alerts.clear(); users.clear(); requests.clear(); donations.clear(); history.clear(); acts.clear();
    while (getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        auto p = splitTab(line);
        const string& t = p[0];
        auto I = [&](size_t i) { return i < p.size() ? atoi(p[i].c_str()) : 0; };
        auto T = [&](size_t i) { return i < p.size() ? p[i] : string(); };
        if (t == "M") { nextArea = I(1); nextAlert = I(2); nextUser = I(3); nextReq = I(4); nextRun = I(5); nextDon = I(6); nextAct = I(7); }
        else if (t == "I") { inventory[0] = I(1); inventory[1] = I(2); inventory[2] = I(3); }
        else if (t == "A" && p.size() >= 12) {
            Area a; a.id = I(1); a.name = T(2); a.type = T(3); a.severity = I(4); a.population = I(5);
            for (int k = 0; k < 3; k++) { a.need[k] = I(6 + k); a.got[k] = I(9 + k); }
            areas.push_back(a);
        }
        else if (t == "L") alerts.push_back({I(1), T(2), T(3), T(4), T(5), T(6)});
        else if (t == "U") users.push_back({I(1), T(2), T(3), T(4), T(5), T(6), T(7), T(8), T(9), T(10), I(11) != 0, T(12), T(13)});
        else if (t == "R") requests.push_back({I(1), T(2), T(3), I(4), T(5), T(6), T(7), I(8), T(9)});
        else if (t == "D") donations.push_back({I(1), I(2), T(3), T(4), I(5), T(6), T(7)});
        else if (t == "H") history.push_back({I(1), T(2), I(3), I(4), I(5), I(6)});
        else if (t == "G") acts.push_back({I(1), T(2), T(3), T(4), T(5)});
        else if (t == "X") lastAllocationJson = T(1);
    }
    return true;
}
static void commit() { dbSave(); }

// ---------------------------------------------------------------- JSON builders
static string areaJson(const Area& a) {
    ostringstream o;
    o << "{\"id\":" << a.id << ",\"name\":\"" << esc(a.name) << "\",\"type\":\"" << esc(a.type)
      << "\",\"severity\":" << a.severity << ",\"population\":" << a.population
      << ",\"need\":[" << a.need[0] << "," << a.need[1] << "," << a.need[2]
      << "],\"got\":[" << a.got[0] << "," << a.got[1] << "," << a.got[2] << "]}";
    return o.str();
}
static string alertJson(const Alert& a) {
    ostringstream o;
    o << "{\"id\":" << a.id << ",\"title\":\"" << esc(a.title) << "\",\"type\":\"" << esc(a.type)
      << "\",\"level\":\"" << esc(a.level) << "\",\"message\":\"" << esc(a.message)
      << "\",\"time\":\"" << esc(a.time) << "\"}";
    return o.str();
}
// never includes the password hash / salt
static string userJson(const User& u) {
    ostringstream o;
    o << "{\"id\":" << u.id << ",\"name\":\"" << esc(u.name) << "\",\"email\":\"" << esc(u.email) << "\",\"role\":\"" << esc(u.role)
      << "\",\"phone\":\"" << esc(u.phone) << "\",\"skill\":\"" << esc(u.skill) << "\",\"area\":\"" << esc(u.area)
      << "\",\"status\":\"" << esc(u.status) << "\",\"active\":" << (u.active ? "true" : "false")
      << ",\"created\":\"" << esc(u.created) << "\",\"lastLogin\":\"" << esc(u.lastLogin) << "\"}";
    return o.str();
}
static string volJson(const User& u) {
    ostringstream o;
    o << "{\"id\":" << u.id << ",\"name\":\"" << esc(u.name) << "\",\"email\":\"" << esc(u.email) << "\",\"phone\":\"" << esc(u.phone)
      << "\",\"skill\":\"" << esc(u.skill) << "\",\"area\":\"" << esc(u.area) << "\",\"status\":\"" << esc(u.status) << "\"}";
    return o.str();
}
static string reqJson(const Request& r) {
    ostringstream o;
    o << "{\"id\":" << r.id << ",\"area\":\"" << esc(r.area) << "\",\"item\":\"" << esc(r.item)
      << "\",\"qty\":" << r.qty << ",\"note\":\"" << esc(r.note) << "\",\"status\":\""
      << esc(r.status) << "\",\"time\":\"" << esc(r.time) << "\",\"userId\":" << r.userId << ",\"by\":\"" << esc(r.by) << "\"}";
    return o.str();
}
static string donJson(const Donation& d) {
    ostringstream o;
    o << "{\"id\":" << d.id << ",\"userId\":" << d.userId << ",\"by\":\"" << esc(d.by) << "\",\"item\":\"" << esc(d.item)
      << "\",\"qty\":" << d.qty << ",\"note\":\"" << esc(d.note) << "\",\"time\":\"" << esc(d.time) << "\"}";
    return o.str();
}
static string runJson(const Run& h) {
    ostringstream o;
    o << "{\"id\":" << h.id << ",\"time\":\"" << esc(h.time) << "\",\"food\":" << h.food
      << ",\"blankets\":" << h.blankets << ",\"aid\":" << h.aid << ",\"total\":" << h.total << "}";
    return o.str();
}
static string actJson(const Act& g) {
    ostringstream o;
    o << "{\"id\":" << g.id << ",\"time\":\"" << esc(g.time) << "\",\"who\":\"" << esc(g.who) << "\",\"role\":\"" << esc(g.role)
      << "\",\"action\":\"" << esc(g.action) << "\"}";
    return o.str();
}
template <typename T, typename F>
static string listJson(const vector<T>& v, F f, bool newestFirst = false) {
    string s = "[";
    for (size_t i = 0; i < v.size(); i++) {
        const T& item = newestFirst ? v[v.size() - 1 - i] : v[i];
        if (i) s += ",";
        s += f(item);
    }
    return s + "]";
}
static string invJson() {
    ostringstream o;
    o << "[" << inventory[0] << "," << inventory[1] << "," << inventory[2] << "]";
    return o.str();
}
static string err(const string& m) { return "{\"error\":\"" + esc(m) + "\"}"; }

// ---------------------------------------------------------------- domain logic
static void addArea(const string& name, const string& type, int sev, int pop) {
    Area a;
    a.id = nextArea++;
    a.name = name;
    a.type = type;
    a.severity = max(1, min(5, sev));
    a.population = max(1, pop);
    a.need[0] = a.population;                       // 1 food pack per person
    a.need[1] = max(1, a.population / 2);           // 1 blanket per 2 people
    a.need[2] = max(1, a.population / 10);          // 1 first-aid kit per 10 people
    for (int k = 0; k < 3; k++) a.got[k] = 0;
    areas.push_back(a);
}

// ***** THE CORE C++ FEATURE *****
// For every supply type:
//   1. remaining need  = need - already delivered
//   2. if inventory covers everyone -> fulfil everyone
//   3. otherwise share inventory in proportion to (remaining need x severity),
//      then hand out leftover units one-by-one to the most severe areas.
static string allocateSupplies() {
    size_t n = areas.size();
    vector<array<int, 3>> given(n, array<int, 3>{0, 0, 0});

    for (int k = 0; k < 3; k++) {
        vector<int> rem(n), give(n, 0);
        long long totalRem = 0;
        double sumW = 0;
        for (size_t i = 0; i < n; i++) {
            rem[i] = max(0, areas[i].need[k] - areas[i].got[k]);
            totalRem += rem[i];
            sumW += (double)rem[i] * areas[i].severity;
        }
        if (totalRem == 0 || inventory[k] <= 0) continue;

        if (inventory[k] >= totalRem) {
            give = rem;
        } else {
            int used = 0;
            for (size_t i = 0; i < n; i++) {
                double share = inventory[k] * (double)rem[i] * areas[i].severity / sumW;
                give[i] = min(rem[i], (int)floor(share));
                used += give[i];
            }
            int left = inventory[k] - used;
            vector<size_t> order(n);
            iota(order.begin(), order.end(), 0);
            sort(order.begin(), order.end(), [&](size_t a, size_t b) {
                if (areas[a].severity != areas[b].severity) return areas[a].severity > areas[b].severity;
                return rem[a] > rem[b];
            });
            bool progress = true;
            while (left > 0 && progress) {
                progress = false;
                for (size_t idx : order) {
                    if (left <= 0) break;
                    if (give[idx] < rem[idx]) { give[idx]++; left--; progress = true; }
                }
            }
        }
        for (size_t i = 0; i < n; i++) {
            areas[i].got[k] += give[i];
            inventory[k] -= give[i];
            given[i][k] = give[i];
        }
    }

    // Update request statuses
    for (auto& r : requests) {
        if (r.status == "Fulfilled") continue;
        int ai = findAreaByName(r.area), k = itemIndex(r.item);
        if (ai < 0 || k < 0) continue;
        if (areas[ai].got[k] >= areas[ai].need[k]) r.status = "Fulfilled";
        else if (given[ai][k] > 0) r.status = "Partial";
    }

    long long total = 0, tk[3] = {0, 0, 0};
    ostringstream o;
    o << "{\"results\":[";
    for (size_t i = 0; i < n; i++) {
        if (i) o << ",";
        for (int k = 0; k < 3; k++) tk[k] += given[i][k];
        total += given[i][0] + given[i][1] + given[i][2];
        o << "{\"area\":\"" << esc(areas[i].name) << "\",\"severity\":" << areas[i].severity
          << ",\"food\":" << given[i][0] << ",\"blankets\":" << given[i][1]
          << ",\"aid\":" << given[i][2] << "}";
    }
    o << "],\"total\":" << total << ",\"time\":\"" << nowStr() << "\",\"inventory\":" << invJson() << "}";
    lastAllocationJson = o.str();

    if (total > 0) {                                   // record the run in the history table
        history.push_back({nextRun++, nowStr(), (int)tk[0], (int)tk[1], (int)tk[2], (int)total});
        if (history.size() > 50) history.erase(history.begin());
    }
    commit();
    return lastAllocationJson;
}



static string dashboardJson() {
    long long people = 0, need[3] = {0, 0, 0}, got[3] = {0, 0, 0};
    for (auto& a : areas) {
        people += a.population;
        for (int k = 0; k < 3; k++) { need[k] += a.need[k]; got[k] += a.got[k]; }
    }
    int vols = 0, avail = 0, pending = 0;
    for (auto& u : users) if (u.role == "volunteer" && u.active) { vols++; if (u.status == "Available") avail++; }
    for (auto& r : requests) if (r.status != "Fulfilled") pending++;
    ostringstream o;
    o << "{\"alerts\":" << alerts.size() << ",\"areas\":" << areas.size()
      << ",\"people\":" << people << ",\"volunteers\":" << vols
      << ",\"available\":" << avail << ",\"pending\":" << pending
      << ",\"inventory\":" << invJson()
      << ",\"need\":[" << need[0] << "," << need[1] << "," << need[2] << "]"
      << ",\"got\":[" << got[0] << "," << got[1] << "," << got[2] << "]"
      << ",\"last\":" << lastAllocationJson << "}";
    return o.str();
}

// operational data only (users/accounts are NOT touched by "Reset Demo Data")
static void seedOps() {
    areas.clear(); alerts.clear(); requests.clear(); donations.clear(); history.clear();
    nextArea = nextAlert = nextReq = nextRun = nextDon = 1;
    inventory[0] = 2000; inventory[1] = 900; inventory[2] = 250;
    lastAllocationJson = "{\"results\":[]}";

    addArea("Wayanad, Kerala", "Flood", 5, 1800);
    addArea("Brahmaputra Belt, Assam", "Flood", 4, 2500);
    addArea("Odisha Coast", "Cyclone", 4, 1400);
    addArea("Uttarakhand Forests", "Wildfire", 3, 600);

    alerts.push_back({nextAlert++, "Flash Flood Warning - Wayanad", "Flood", "Critical",
                      "Rivers above danger level. Move to higher ground and relief camps immediately.", nowStr()});
    alerts.push_back({nextAlert++, "Cyclone Landfall Expected", "Cyclone", "High",
                      "Cyclone expected to hit the Odisha coast within 24 hours. Fishermen must return.", nowStr()});
    alerts.push_back({nextAlert++, "Forest Fire Spreading", "Wildfire", "Medium",
                      "Fire front moving north-east in Uttarakhand. Villages on standby for evacuation.", nowStr()});
    alerts.push_back({nextAlert++, "Brahmaputra Embankment Breach", "Flood", "High",
                      "Embankment breach reported. Boats and rescue teams requested.", nowStr()});

    User* demo = findByEmail("user@reliefnet.com");
    int uid = demo ? demo->id : 0;
    string by = demo ? demo->name : "Anonymous";
    requests.push_back({nextReq++, "Wayanad, Kerala", "Food", 500, "Urgent - camps out of rations", "Pending", nowStr(), uid, by});
    requests.push_back({nextReq++, "Odisha Coast", "Blankets", 300, "Cyclone shelters", "Pending", nowStr(), uid, by});
    areas[0].need[0] += 500;       // the seed requests also raise the need, like real ones do
    areas[2].need[1] += 300;
}
static void seedUsers() {
    users.clear(); nextUser = 1;
    users.push_back(makeUser("Administrator", ADMIN_EMAIL, "admin", ADMIN_PASS, "", "", ""));
    users.push_back(makeUser("Demo User", "user@reliefnet.com", "user", "User@12345", "+91 90000 00001", "", ""));
    users.push_back(makeUser("Anita Rao", "volunteer@reliefnet.com", "volunteer", "Volunteer@123", "+91 98450 11122", "Medical", "Wayanad, Kerala"));
    users.push_back(makeUser("Rahul Verma", "rahul@reliefnet.com", "volunteer", "Volunteer@123", "+91 98765 43210", "Rescue / Boats", "Brahmaputra Belt, Assam"));
    users.back().status = "Deployed";
    users.push_back(makeUser("Meera Nair", "meera@reliefnet.com", "volunteer", "Volunteer@123", "+91 90080 55667", "Logistics", "Any area"));
}
static void seedAll() { acts.clear(); nextAct = 1; seedUsers(); seedOps(); act("System", "system", "Database created with demo data"); }

// ---------------------------------------------------------------- HTTP layer
static void sendAll(sock_t s, const string& d) {
    size_t sent = 0;
    while (sent < d.size()) {
        int n = (int)send(s, d.data() + sent, (int)(d.size() - sent), 0);
        if (n <= 0) break;
        sent += n;
    }
}
static void respond(sock_t s, int code, const string& type, const string& body, const char* cache = "no-store") {
    const char* st = code == 200 ? "OK" : code == 204 ? "No Content" : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized"
                   : code == 403 ? "Forbidden" : code == 404 ? "Not Found" : code == 429 ? "Too Many Requests" : "Error";
    ostringstream h;
    h << "HTTP/1.1 " << code << " " << st << "\r\nContent-Type: " << type
      << "\r\nContent-Length: " << body.size()
      << "\r\nAccess-Control-Allow-Origin: *\r\nAccess-Control-Allow-Headers: Content-Type, Authorization"
      << "\r\nAccess-Control-Allow-Methods: GET, POST, OPTIONS"
      << "\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer"
      << "\r\nCache-Control: " << cache << "\r\nConnection: close\r\n\r\n";
    sendAll(s, h.str() + body);
}
static void json(sock_t s, int code, const string& body) { respond(s, code, "application/json; charset=utf-8", body); }

static string mimeOf(const string& p) {
    auto ends = [&](const char* e) { size_t l = strlen(e); return p.size() >= l && p.compare(p.size() - l, l, e) == 0; };
    if (ends(".html")) return "text/html; charset=utf-8";
    if (ends(".css"))  return "text/css; charset=utf-8";
    if (ends(".js"))   return "application/javascript; charset=utf-8";
    if (ends(".json")) return "application/json";
    if (ends(".svg"))  return "image/svg+xml";
    if (ends(".png"))  return "image/png";
    if (ends(".jpg") || ends(".jpeg")) return "image/jpeg";
    if (ends(".webp")) return "image/webp";
    if (ends(".ico"))  return "image/x-icon";
    return "application/octet-stream";
}
static bool readFile(const string& path, string& out) {
    ifstream f(path, ios::binary);
    if (!f) return false;
    ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

#define NEED(cond) if (!(cond)) return json(c, 403, err("You do not have permission to do this"))

static void handleApi(sock_t c, const string& method, const string& path, const string& raw, const string& token) {
    Body b = parseJson(raw);
    bool GET = method == "GET", POST = method == "POST";

    // =============== public routes (no login needed) ===============
    if (path == "/api/health" && GET) return json(c, 200, "{\"ok\":true}");
    if (path == "/api/public/areas" && GET) {                  // names only, for the volunteer sign-up form
        string s = "[";
        for (size_t i = 0; i < areas.size(); i++) s += (i ? "," : "") + string("\"") + esc(areas[i].name) + "\"";
        return json(c, 200, s + "]");
    }
    if (path == "/api/login" && POST) {
        string email = lowerStr(S(b, "email")), pw = b.count("password") ? b["password"] : "", role = S(b, "role");
        if (email.empty() || pw.empty()) return json(c, 400, err("Enter your email and password"));
        time_t now = time(nullptr);
        Fail& f = fails[email];
        if (f.until > now) return json(c, 429, err("Too many failed attempts. Try again in " + to_string((long long)(f.until - now)) + " seconds"));
        User* u = findByEmail(email);
        bool ok = sameStr(hashPw(pw, u ? u->salt : string("0000000000000000")), u ? u->hash : string("x"));   // always hash: no timing leak
        if (!u || !ok) {
            if (++f.n >= 5) { f.until = now + 60; f.n = 0; }
            act(email, "-", "Failed login attempt");
            commit();
            return json(c, 401, err("Incorrect email or password"));
        }
        if (!u->active) return json(c, 403, err("This account has been disabled. Please contact the administrator"));
        if (!role.empty() && role != u->role) {
            string nice = u->role == "user" ? "User" : u->role == "volunteer" ? "Volunteer" : "Admin";
            return json(c, 403, err("This is a " + nice + " account - please use the " + nice + " tab to sign in"));
        }
        f.n = 0; f.until = 0;
        u->lastLogin = nowStr();
        string tok = randomHex(32);
        sessions[tok] = {u->id, now + 12 * 3600};
        act(u->name, u->role, "Logged in");
        commit();
        return json(c, 200, "{\"token\":\"" + tok + "\",\"user\":" + userJson(*u) + "}");
    }
    if (path == "/api/register" && POST) {
        string name = S(b, "name"), email = lowerStr(S(b, "email")), pw = b.count("password") ? b["password"] : "";
        string role = S(b, "role"), phone = S(b, "phone"), skill = S(b, "skill"), area = S(b, "area");
        if (role != "user" && role != "volunteer") return json(c, 400, err("Choose User or Volunteer"));
        if (name.empty() || name.size() > 80) return json(c, 400, err("Enter your name (max 80 characters)"));
        if (!validEmail(email)) return json(c, 400, err("Enter a valid email address"));
        string pp = pwProblem(pw);
        if (!pp.empty()) return json(c, 400, err(pp));
        if (findByEmail(email)) return json(c, 400, err("An account with this email already exists"));
        if (role == "volunteer") {
            if (!validPhone(phone)) return json(c, 400, err("Volunteers must enter a valid phone number (7-15 digits)"));
            if (skill.empty()) skill = "General";
            if (area.empty() || (area != "Any area" && findAreaByName(area) < 0)) area = "Any area";
        } else {
            if (!phone.empty() && !validPhone(phone)) return json(c, 400, err("Enter a valid phone number or leave it empty"));
            skill = ""; area = "";
        }
        User u = makeUser(name, email, role, pw, phone, skill, area);
        u.lastLogin = nowStr();
        users.push_back(u);
        string tok = randomHex(32);
        sessions[tok] = {u.id, time(nullptr) + 12 * 3600};
        act(u.name, u.role, "Registered a new " + role + " account");
        commit();
        return json(c, 200, "{\"token\":\"" + tok + "\",\"user\":" + userJson(u) + "}");
    }

    // =============== everything below needs a valid login ===============
    User* mp = authUser(token);
    if (!mp) return json(c, 401, err("Please log in to continue"));
    const User M = *mp;                        // copy: the vector may change below
    const bool admin = M.role == "admin", volunteer = M.role == "volunteer", seeker = M.role == "user";

    if (path == "/api/me" && GET) return json(c, 200, "{\"user\":" + userJson(M) + "}");
    if (path == "/api/logout" && POST) {
        sessions.erase(token);
        act(M.name, M.role, "Logged out");
        commit();
        return json(c, 200, "{\"ok\":true}");
    }
    if (path == "/api/password" && POST) {
        string oldp = b.count("oldPassword") ? b["oldPassword"] : "", newp = b.count("newPassword") ? b["newPassword"] : "";
        if (!sameStr(hashPw(oldp, M.salt), M.hash)) return json(c, 400, err("Your current password is incorrect"));
        string pp = pwProblem(newp);
        if (!pp.empty()) return json(c, 400, err(pp));
        mp->salt = randomHex(16); mp->hash = hashPw(newp, mp->salt);
        act(M.name, M.role, "Changed password");
        commit();
        return json(c, 200, "{\"ok\":true}");
    }

    // ---- alerts (everyone reads, admin writes)
    if (path == "/api/alerts" && GET) return json(c, 200, listJson(alerts, alertJson, true));
    if (path == "/api/alerts" && POST) {
        NEED(admin);
        string title = S(b, "title"), type = S(b, "type"), level = S(b, "level"), msg = S(b, "message");
        if (title.empty()) return json(c, 400, err("Alert title is required"));
        if (title.size() > 120) return json(c, 400, err("Title is too long (max 120 characters)"));
        if (msg.size() > 500) return json(c, 400, err("Message is too long (max 500 characters)"));
        if (!oneOf(type, TYPES)) return json(c, 400, err("Choose a valid disaster type"));
        if (!oneOf(level, LEVELS)) level = "Medium";
        alerts.push_back({nextAlert++, title, type, level, msg.empty() ? "Stay alert and follow official instructions." : msg, nowStr()});
        act(M.name, M.role, "Published alert: " + title);
        commit();
        return json(c, 200, alertJson(alerts.back()));
    }
    if (path == "/api/alerts/delete" && POST) {
        NEED(admin);
        int id = (int)N(b, "id", -1);
        for (size_t i = 0; i < alerts.size(); i++)
            if (alerts[i].id == id) { act(M.name, M.role, "Deleted alert: " + alerts[i].title); alerts.erase(alerts.begin() + i); commit(); return json(c, 200, "{\"ok\":true}"); }
        return json(c, 404, err("Alert not found"));
    }
    // ---- areas (everyone reads, admin writes)
    if (path == "/api/areas" && GET) return json(c, 200, listJson(areas, areaJson));
    if (path == "/api/areas" && POST) {
        NEED(admin);
        string name = S(b, "name"), type = S(b, "type");
        if (name.empty()) return json(c, 400, err("Area name is required"));
        if (name.size() > 80) return json(c, 400, err("Area name is too long (max 80 characters)"));
        if (findAreaByName(name) >= 0) return json(c, 400, err("This area already exists"));
        if (!oneOf(type, TYPES)) return json(c, 400, err("Choose a valid disaster type"));
        long long pop = N(b, "population", 0), sev = N(b, "severity", 3);
        if (pop <= 0) return json(c, 400, err("Population must be greater than 0"));
        if (pop > 100000000) return json(c, 400, err("Population is unrealistically large"));
        addArea(name, type, (int)sev, (int)pop);
        act(M.name, M.role, "Added affected area: " + name);
        commit();
        return json(c, 200, areaJson(areas.back()));
    }
    if (path == "/api/areas/delete" && POST) {
        NEED(admin);
        int id = (int)N(b, "id", -1);
        for (size_t i = 0; i < areas.size(); i++)
            if (areas[i].id == id) {
                string nm = areas[i].name;
                areas.erase(areas.begin() + i);
                requests.erase(remove_if(requests.begin(), requests.end(), [&](const Request& r) { return r.area == nm; }), requests.end());
                for (auto& u : users) if (u.area == nm) u.area = "Any area";
                act(M.name, M.role, "Removed affected area: " + nm);
                commit();
                return json(c, 200, "{\"ok\":true}");
            }
        return json(c, 404, err("Area not found"));
    }
    // ---- volunteers directory (admin + volunteers)
    if (path == "/api/volunteers" && GET) {
        NEED(admin || volunteer);
        vector<User> vs;
        for (auto& u : users) if (u.role == "volunteer" && u.active) vs.push_back(u);
        return json(c, 200, listJson(vs, volJson, true));
    }
    if (path == "/api/volunteers/toggle" && POST) {
        int id = (int)N(b, "id", -1);
        NEED(admin || (volunteer && id == M.id));              // volunteers can only change their own status
        User* v = findUser(id);
        if (!v || v->role != "volunteer") return json(c, 404, err("Volunteer not found"));
        v->status = (v->status == "Available") ? "Deployed" : "Available";
        act(M.name, M.role, "Set " + v->name + " to " + v->status);
        commit();
        return json(c, 200, volJson(*v));
    }
    // ---- supply requests: users see only their own, admin + volunteers see all
    if (path == "/api/requests" && GET) {
        vector<Request> out;
        for (auto& r : requests) if (!seeker || r.userId == M.id) out.push_back(r);
        return json(c, 200, listJson(out, reqJson, true));
    }
    if (path == "/api/requests" && POST) {
        NEED(seeker || admin);
        string area = S(b, "area"), item = S(b, "item"), note = S(b, "note");
        long long qty = N(b, "qty", 0);
        int ai = findAreaByName(area), k = itemIndex(item);
        if (ai < 0) return json(c, 400, err("Please choose a valid affected area"));
        if (k < 0)  return json(c, 400, err("Please choose a valid item"));
        if (qty <= 0) return json(c, 400, err("Quantity must be greater than 0"));
        if (qty > 1000000) return json(c, 400, err("Quantity is unrealistically large"));
        if (note.size() > 200) return json(c, 400, err("Note is too long (max 200 characters)"));
        areas[ai].need[k] += (int)qty;  // the request raises the area's need
        requests.push_back({nextReq++, area, ITEMS[k], (int)qty, note, "Pending", nowStr(), M.id, M.name});
        act(M.name, M.role, "Requested " + to_string(qty) + " x " + ITEMS[k] + " for " + area);
        commit();
        return json(c, 200, reqJson(requests.back()));
    }
    if (path == "/api/requests/provide" && POST) {
        NEED(volunteer);
        int id = (int)N(b, "id", -1);
        for (auto& r : requests) if (r.id == id) {
            if (r.status != "Pending") return json(c, 409, err("This request is no longer pending"));
            int ai = findAreaByName(r.area), k = itemIndex(r.item);
            if (ai < 0 || k < 0) return json(c, 500, err("The request has an invalid area or item"));
            int remaining = max(0, areas[ai].need[k] - areas[ai].got[k]);
            areas[ai].got[k] += min(r.qty, remaining);
            r.status = "Fulfilled";
            act(M.name, M.role, "Provided " + to_string(r.qty) + " x " + r.item + " for request #" + to_string(r.id) + " in " + r.area);
            commit();
            return json(c, 200, "{\"ok\":true,\"request\":" + reqJson(r) + "}");
        }
        return json(c, 404, err("Request not found"));
    }
    if (path == "/api/requests/delete" && POST) {
        int id = (int)N(b, "id", -1);
        for (size_t i = 0; i < requests.size(); i++)
            if (requests[i].id == id) {
                NEED(admin || requests[i].userId == M.id);
                Request r = requests[i];
                if (r.status != "Fulfilled") {           // cancelling gives the extra need back
                    int ai = findAreaByName(r.area), k = itemIndex(r.item);
                    if (ai >= 0 && k >= 0) areas[ai].need[k] = max(max(1, areas[ai].got[k]), areas[ai].need[k] - r.qty);
                }
                requests.erase(requests.begin() + i);
                act(M.name, M.role, "Cancelled request #" + to_string(id) + " (" + r.item + ", " + r.area + ")");
                commit();
                return json(c, 200, "{\"ok\":true}");
            }
        return json(c, 404, err("Request not found"));
    }
    // ---- donations: volunteers share resources (admin sees everything)
    if (path == "/api/donations" && GET) {
        NEED(admin || volunteer);
        vector<Donation> out;
        for (auto& d : donations) if (admin || d.userId == M.id) out.push_back(d);
        return json(c, 200, listJson(out, donJson, true));
    }
    if (path == "/api/donations" && POST) {
        NEED(admin || volunteer);
        int k = itemIndex(S(b, "item"));
        long long qty = N(b, "qty", 0);
        string note = S(b, "note");
        if (k < 0 || qty <= 0) return json(c, 400, err("Choose an item and a positive quantity"));
        if (qty > 10000000) return json(c, 400, err("Quantity is unrealistically large"));
        if (note.size() > 200) return json(c, 400, err("Note is too long (max 200 characters)"));
        inventory[k] += (int)qty;
        donations.push_back({nextDon++, M.id, M.name, ITEMS[k], (int)qty, note, nowStr()});
        act(M.name, M.role, "Shared " + to_string(qty) + " x " + ITEMS[k] + " with the warehouse");
        commit();
        return json(c, 200, "{\"ok\":true,\"inventory\":" + invJson() + "}");
    }
    // ---- inventory / allocation / dashboard / history / reset
    if (path == "/api/inventory" && GET) return json(c, 200, invJson());
    if (path == "/api/inventory" && POST) {
        NEED(admin);
        int k = itemIndex(S(b, "item"));
        long long qty = N(b, "qty", 0);
        if (k < 0 || qty <= 0) return json(c, 400, err("Choose an item and a positive quantity"));
        if (qty > 10000000) return json(c, 400, err("Quantity is unrealistically large"));
        inventory[k] += (int)qty;
        act(M.name, M.role, "Added " + to_string(qty) + " x " + ITEMS[k] + " to the warehouse");
        commit();
        return json(c, 200, invJson());
    }
    if (path == "/api/allocate" && POST) {
        NEED(admin);
        string r = allocateSupplies();
        act(M.name, M.role, "Ran supply allocation");
        commit();
        return json(c, 200, r);
    }
    if (path == "/api/dashboard" && GET) return json(c, 200, dashboardJson());
    if (path == "/api/history" && GET) { NEED(admin || volunteer); return json(c, 200, listJson(history, runJson, true)); }
    if (path == "/api/reset" && POST) {
        NEED(admin);
        seedOps();
        act(M.name, M.role, "Reset demo data (accounts kept)");
        commit();
        return json(c, 200, "{\"ok\":true}");
    }

    // ---- admin console
    if (path == "/api/admin/users" && GET) { NEED(admin); return json(c, 200, listJson(users, userJson, true)); }
    if (path == "/api/admin/activity" && GET) {
        NEED(admin);
        vector<Act> recent(acts.size() > 200 ? acts.end() - 200 : acts.begin(), acts.end());
        return json(c, 200, listJson(recent, actJson, true));
    }
    if ((path == "/api/admin/users/toggle" || path == "/api/admin/users/delete") && POST) {
        NEED(admin);
        int id = (int)N(b, "id", -1);
        User* t = findUser(id);
        if (!t) return json(c, 404, err("Account not found"));
        if (t->role == "admin") return json(c, 400, err("Administrator accounts cannot be changed here"));
        if (path == "/api/admin/users/toggle") {
            t->active = !t->active;
            if (!t->active) dropSessions(id);
            act(M.name, M.role, string(t->active ? "Enabled" : "Disabled") + " account " + t->email);
        } else {
            dropSessions(id);
            act(M.name, M.role, "Deleted account " + t->email);
            users.erase(users.begin() + (t - &users[0]));
        }
        commit();
        return json(c, 200, "{\"ok\":true}");
    }

    json(c, 404, err("Unknown API route"));
}

static void handleClient(sock_t c) {
    // ---- read request
    string data;
    char buf[4096];
    size_t hdrEnd = string::npos;
    while (hdrEnd == string::npos) {
        int n = (int)recv(c, buf, sizeof buf, 0);
        if (n <= 0) return;
        data.append(buf, n);
        hdrEnd = data.find("\r\n\r\n");
        if (data.size() > 1000000) return;
    }
    string head = data.substr(0, hdrEnd), method, target;
    istringstream ls(head);
    ls >> method >> target;
    size_t q = target.find('?');
    string path = (q == string::npos) ? target : target.substr(0, q);

    string lower = head;
    transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    size_t cl = lower.find("content-length:"), len = 0;
    if (cl != string::npos) len = (size_t)atol(head.c_str() + cl + 15);
    if (len > 1000000) return respond(c, 400, "text/plain", "Body too large");

    string token;                                     // Authorization: Bearer <token>
    size_t ap = lower.find("authorization:");
    if (ap != string::npos) {
        size_t s = ap + 14;
        while (s < head.size() && head[s] == ' ') s++;
        if (lower.compare(s, 7, "bearer ") == 0) {
            s += 7;
            size_t e = head.find("\r\n", s);
            token = trim(head.substr(s, e == string::npos ? string::npos : e - s));
        }
    }
    string body = data.substr(hdrEnd + 4);
    while (body.size() < len) {
        int n = (int)recv(c, buf, sizeof buf, 0);
        if (n <= 0) break;
        body.append(buf, n);
    }

    if (method == "OPTIONS") return respond(c, 204, "text/plain", "");
    if (path.rfind("/api/", 0) == 0) return handleApi(c, method, path, body, token);

    // ---- static files
    if (path == "/") path = "/index.html";
    if (path.find("..") != string::npos) return respond(c, 400, "text/plain", "Bad path");
    string content;
    if (!readFile(webRoot + path, content)) return respond(c, 404, "text/plain", "404 Not Found");
    string mt = mimeOf(path);
    respond(c, 200, mt, content, mt.rfind("image/", 0) == 0 ? "public, max-age=3600" : "no-store");
}

int main(int argc, char** argv) {
    if (argc > 1 && string(argv[1]) == "--selftest") {        // quick check of the SHA-256 implementation
        cout << toHex(sha256bin("abc")) << "\n";
        return 0;
    }
    if (argc > 1) {
        if (argc != 3 || string(argv[1]) != "--port") {
            cerr << "Usage: reliefnet [--port <1-65535>]\n";
            return 2;
        }
        char* end = nullptr;
        long requestedPort = strtol(argv[2], &end, 10);
        if (end == argv[2] || *end != '\0' || requestedPort < 1 || requestedPort > 65535) {
            cerr << "ERROR: port must be a number from 1 to 65535\n";
            return 2;
        }
        PORT = (int)requestedPort;
    }
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { cerr << "WSAStartup failed\n"; return 1; }
#else
    signal(SIGPIPE, SIG_IGN);
#endif

    // Locate the website folder whether we run from the project root or backend/
    string probe, root;
    if (readFile("public/index.html", probe)) { webRoot = "public"; root = ""; }
    else if (readFile("../public/index.html", probe)) { webRoot = "../public"; root = "../"; }
    else { cerr << "ERROR: cannot find public/index.html. Run the server from the ReliefNet folder.\n"; return 1; }

    // ---- database: open existing file or create it with seed data
    dbDir = root + "data";
    dbFile = dbDir + "/reliefnet.db";
    MKDIR(dbDir.c_str());
    bool existed;
    { ifstream t(dbFile); existed = (bool)t; }
    if (existed && dbLoad()) {
        cout << "  Database loaded: " << dbFile << "  (" << users.size() << " accounts, " << areas.size() << " areas, "
             << alerts.size() << " alerts, " << requests.size() << " requests)\n";
        if (!any_of(users.begin(), users.end(), [](const User& u) { return u.role == "admin"; })) {   // safety net
            users.push_back(makeUser("Administrator", ADMIN_EMAIL, "admin", ADMIN_PASS, "", "", ""));
            dbSave();
            cout << "  Admin account re-created: " << ADMIN_EMAIL << "\n";
        }
    } else {
        if (existed) {                                         // older database format -> keep a backup, start fresh
            string bak = dbFile + ".old.bak";
            remove(bak.c_str());
            rename(dbFile.c_str(), bak.c_str());
            cout << "  Old database format found - backed up to " << bak << "\n";
        }
        seedAll();
        if (!dbSave()) { cerr << "ERROR: cannot create the database file in '" << dbDir << "'\n"; return 1; }
        cout << "  New database created: " << dbFile << "\n"
             << "  ADMIN LOGIN  ->  " << ADMIN_EMAIL << "  /  " << ADMIN_PASS << "\n";
    }

    sock_t srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv == INVALID_SOCKET) { cerr << "Could not create socket\n"; return 1; }
    int yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof yes);

    sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // localhost only (no firewall prompt)
    addr.sin_port = htons(PORT);
    if (bind(srv, (sockaddr*)&addr, sizeof addr) < 0) {
        cerr << "ERROR: port " << PORT << " is busy. Close the other program or change PORT.\n";
        return 1;
    }
    listen(srv, 64);

    cout << "\n  =====================================================\n"
         << "   RELIEFNET is running!\n"
         << "   Open in your browser:  http://localhost:" << PORT << "\n"
         << "   Press Ctrl+C to stop.\n"
         << "  =====================================================\n\n";

    while (true) {
        sock_t c = accept(srv, nullptr, nullptr);
        if (c == INVALID_SOCKET) continue;
        // Short timeout so idle "preconnect" sockets from browsers never block us
#ifdef _WIN32
        DWORD ms = 500;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&ms, sizeof ms);
#else
        timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 500000;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof tv);
#endif
        handleClient(c);
        CLOSESOCK(c);
    }
}
