// unzip and zip: read and write .zip archives on LittleFS. unzip handles both
// stored and deflated entries (inflate via the ROM's tinfl, like gunzip); zip
// writes stored (uncompressed) entries, which every unzip can read. Our own small
// versions: no passwords, no zip64. Zip-slip paths ("../") are refused.
#include <Arduino.h>
#include <string.h>

#include <vector>

#include "../../shell/session.h"
#include "../../term/terminal.h"
#include "../../vfs/vfs.h"
#include "list.h"
#include "miniz.h"

namespace {

uint32_t crc32_update(uint32_t crc, const uint8_t* buf, size_t len) {
  crc = ~crc;
  while (len--) {
    crc ^= *buf++;
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1)));
  }
  return ~crc;
}

uint16_t rd16(const uint8_t* p) { return p[0] | (p[1] << 8); }
uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
void wr16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
void wr32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

// Rejects absolute paths and anything with a "..", so an archive can't escape the target.
bool safe_name(const char* name) {
  if (name[0] == '/' || name[0] == '\\') return false;
  if (strstr(name, "..")) return false;
  return true;
}

// Make every parent folder of `path` (a full vfs path).
void make_parents(const String& path) {
  int slash = path.lastIndexOf('/');
  for (int i = 1; i < slash; i++) {
    if (path[i] == '/') {
      String dir = path.substring(0, i);
      const char* e;
      if (!vfs::exists(dir)) vfs::make_dir(dir, &e);
    }
  }
  if (slash > 0) {
    String dir = path.substring(0, slash);
    const char* e;
    if (!vfs::exists(dir)) vfs::make_dir(dir, &e);
  }
}

// ------------------------------------------------------------------ unzip
struct Entry {
  String name;
  uint16_t method;
  uint32_t crc, comp, uncomp, local_off;
};

bool read_at(File& f, uint32_t off, uint8_t* buf, size_t n) {
  return f.seek(off) && f.read(buf, n) == (int)n;
}

// Searches the last `window` bytes for the End Of Central Directory record.
bool scan_eocd(File& f, uint32_t window, uint16_t& count, uint32_t& cd_off) {
  uint32_t size = f.size();
  uint32_t scan = size < window ? size : window;
  if (scan < 22) return false;
  std::vector<uint8_t> buf(scan);
  if (!read_at(f, size - scan, buf.data(), scan)) return false;
  for (int i = (int)scan - 22; i >= 0; i--) {
    if (rd32(&buf[i]) == 0x06054b50) {
      count = rd16(&buf[i + 10]);
      cd_off = rd32(&buf[i + 16]);
      return true;
    }
  }
  return false;
}

// Finds the End Of Central Directory record: it is at the very end unless the archive
// has a comment, so look at the last 1 KB first and only then at the most a comment allows.
bool find_eocd(File& f, uint16_t& count, uint32_t& cd_off) {
  return scan_eocd(f, 1024, count, cd_off) || (f.size() > 1024 && scan_eocd(f, 65557, count, cd_off));
}

bool read_central(File& f, std::vector<Entry>& out) {
  uint16_t count = 0;
  uint32_t cd = 0;
  if (!find_eocd(f, count, cd)) return false;
  uint32_t off = cd;
  for (int i = 0; i < count; i++) {
    uint8_t h[46];
    if (!read_at(f, off, h, 46) || rd32(h) != 0x02014b50) return false;
    Entry e;
    e.method = rd16(h + 10);
    e.crc = rd32(h + 16);
    e.comp = rd32(h + 20);
    e.uncomp = rd32(h + 24);
    uint16_t nl = rd16(h + 28), el = rd16(h + 30), cl = rd16(h + 32);
    e.local_off = rd32(h + 42);
    std::vector<char> name(nl + 1);
    if (f.read((uint8_t*)name.data(), nl) != nl) return false;
    name[nl] = 0;
    e.name = name.data();
    out.push_back(e);
    off += 46 + nl + el + cl;
  }
  return true;
}

// Writes an entry's data to `dst`, inflating if needed; verifies the CRC.
bool extract_data(File& zip, const Entry& e, File& dst, String* err) {
  uint8_t lh[30];
  if (!read_at(zip, e.local_off, lh, 30) || rd32(lh) != 0x04034b50) {
    *err = "bad local header";
    return false;
  }
  uint32_t data_off = e.local_off + 30 + rd16(lh + 26) + rd16(lh + 28);
  zip.seek(data_off);
  uint32_t crc = 0;

  if (e.method == 0) {  // stored
    uint32_t left = e.comp;
    uint8_t buf[1024];
    while (left) {
      int n = zip.read(buf, left < sizeof(buf) ? left : sizeof(buf));
      if (n <= 0) {
        *err = "short read";
        return false;
      }
      if (dst.write(buf, n) != (size_t)n) {
        *err = "write failed (disk full?)";
        return false;
      }
      crc = crc32_update(crc, buf, n);
      left -= n;
    }
  } else if (e.method == 8) {  // deflate
    void* inf = malloc(sizeof(tinfl_decompressor));
    uint8_t* dict = (uint8_t*)malloc(TINFL_LZ_DICT_SIZE);
    if (!inf || !dict) {
      free(inf);
      free(dict);
      *err = "not enough memory to unpack";
      return false;
    }
    tinfl_init((tinfl_decompressor*)inf);
    uint32_t left = e.comp;
    size_t dict_pos = 0;
    uint8_t in[1024];
    bool ok = true;
    while (ok) {
      int got = 0;
      if (left) {
        got = zip.read(in, left < sizeof(in) ? left : sizeof(in));
        if (got <= 0) {
          *err = "short read";
          ok = false;
          break;
        }
        left -= got;
      }
      const uint8_t* next = in;
      size_t in_left = got;
      for (;;) {
        size_t in_n = in_left, avail = TINFL_LZ_DICT_SIZE - dict_pos;
        tinfl_status st = tinfl_decompress((tinfl_decompressor*)inf, next, &in_n, dict,
                                           dict + dict_pos, &avail,
                                           left ? TINFL_FLAG_HAS_MORE_INPUT : 0);
        next += in_n;
        in_left -= in_n;
        if (avail) {
          if (dst.write(dict + dict_pos, avail) != avail) {
            *err = "write failed (disk full?)";
            ok = false;
            break;
          }
          crc = crc32_update(crc, dict + dict_pos, avail);
          dict_pos = (dict_pos + avail) & (TINFL_LZ_DICT_SIZE - 1);
        }
        if (st < 0) {
          *err = "broken compressed data";
          ok = false;
          break;
        }
        if (st == TINFL_STATUS_DONE) {
          left = 0;
          break;
        }
        if (st == TINFL_STATUS_NEEDS_MORE_INPUT && in_left == 0) break;
        if (st == TINFL_STATUS_HAS_MORE_OUTPUT) continue;
        if (in_left == 0) break;
      }
      if (!left && in_left == 0) break;
    }
    free(inf);
    free(dict);
    if (!ok) return false;
  } else {
    *err = "unsupported compression method";
    return false;
  }
  if (crc != e.crc) {
    *err = "CRC mismatch (file corrupt)";
    return false;
  }
  return true;
}

}  // namespace

int cmd_unzip(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  const char* zipname = nullptr;
  const char* destdir = nullptr;
  bool list_only = false;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-l")) list_only = true;
    else if (!strcmp(argv[i], "-d") && i + 1 < argc) destdir = argv[++i];
    else if (argv[i][0] == '-') {
      o.print("usage: unzip [-l] FILE.zip [-d DIR]   (-l lists; -d extracts into DIR)\r\n");
      return 2;
    } else if (!zipname) zipname = argv[i];
  }
  if (!zipname) {
    o.print("usage: unzip [-l] FILE.zip [-d DIR]\r\n");
    return 2;
  }
  String zp = vfs::resolve(ctx.session.cwd(), zipname);
  if (!vfs::exists(zp) || vfs::is_dir(zp)) {
    o.printf("unzip: cannot find or open %s\r\n", zipname);
    return 9;
  }
  File zip = vfs::open(zp, "r");
  if (!zip) {
    o.printf("unzip: cannot open %s\r\n", zipname);
    return 9;
  }
  std::vector<Entry> entries;
  if (!read_central(zip, entries)) {
    o.printf("unzip: %s is not a valid zip archive (or is zip64/encrypted)\r\n", zipname);
    zip.close();
    return 9;
  }

  String base = destdir ? vfs::resolve(ctx.session.cwd(), destdir) : ctx.session.cwd();
  o.printf("Archive:  %s\r\n", zipname);
  if (list_only) {
    o.print("  Length      Name\r\n---------  ----\r\n");
    uint32_t total = 0;
    int files = 0;
    for (auto& e : entries) {
      o.printf("%9u  %s\r\n", (unsigned)e.uncomp, e.name.c_str());
      total += e.uncomp;
      if (!e.name.endsWith("/")) files++;
    }
    o.printf("---------  ----\r\n%9u  %d file%s\r\n", (unsigned)total, files, files == 1 ? "" : "s");
    zip.close();
    return 0;
  }

  int done = 0, failed = 0;
  for (auto& e : entries) {
    if (!safe_name(e.name.c_str())) {
      o.printf("  skipping unsafe path: %s\r\n", e.name.c_str());
      failed++;
      continue;
    }
    String full = vfs::join(base, e.name);
    if (e.name.endsWith("/")) {
      const char* er;
      if (!vfs::exists(full)) vfs::make_dir(full, &er);
      o.printf("   creating: %s\r\n", e.name.c_str());
      continue;
    }
    make_parents(full);
    File dst = vfs::open(full, "w");
    if (!dst) {
      o.printf("  cannot create %s\r\n", e.name.c_str());
      failed++;
      continue;
    }
    String err;
    if (extract_data(zip, e, dst, &err)) {
      o.printf("  inflating: %s\r\n", e.name.c_str());
      done++;
    } else {
      o.printf("  error in %s: %s\r\n", e.name.c_str(), err.c_str());
      failed++;
    }
    dst.close();
  }
  zip.close();
  o.printf("%d file%s extracted%s\r\n", done, done == 1 ? "" : "s",
           failed ? (String(", ") + failed + " failed").c_str() : "");
  return failed ? 1 : 0;
}

// ------------------------------------------------------------------ zip
namespace {

struct ZipRec {
  String name;
  uint32_t crc, size, offset;
};

// Collects files (recursing into folders when -r). Names are stored relative to `rel_base`.
void gather(const String& path, const String& rel, bool recurse, std::vector<String>& files,
            std::vector<String>& names) {
  if (vfs::is_dir(path)) {
    if (!recurse) return;
    std::vector<vfs::Entry> list;
    const char* e;
    if (!vfs::list(path, list, &e)) return;
    for (auto& it : list) {
      String child = vfs::join(path, it.name);
      String childrel = rel.length() ? rel + "/" + it.name : it.name;
      gather(child, childrel, recurse, files, names);
    }
  } else {
    files.push_back(path);
    names.push_back(rel);
  }
}

bool write_all(File& f, const uint8_t* p, size_t n) { return f.write(p, n) == n; }

}  // namespace

int cmd_zip(Context& ctx, int argc, char** argv) {
  Tty& o = ctx.out;
  bool recurse = false;
  const char* out = nullptr;
  std::vector<const char*> inputs;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-r")) recurse = true;
    else if (argv[i][0] == '-') {
      o.print("usage: zip [-r] OUT.zip FILE|DIR...   (stores without compression)\r\n");
      return 2;
    } else if (!out) out = argv[i];
    else inputs.push_back(argv[i]);
  }
  if (!out || inputs.empty()) {
    o.print("usage: zip [-r] OUT.zip FILE|DIR...\r\n");
    return 2;
  }

  std::vector<String> files, names;
  for (auto in : inputs) {
    String p = vfs::resolve(ctx.session.cwd(), in);
    if (!vfs::exists(p)) {
      o.printf("zip: %s: no such file or directory\r\n", in);
      continue;
    }
    gather(p, vfs::basename(p), recurse, files, names);
  }
  if (files.empty()) {
    o.print("zip: nothing to add\r\n");
    return 1;
  }

  String op = vfs::resolve(ctx.session.cwd(), out);
  if (!op.endsWith(".zip")) op += ".zip";
  for (size_t i = 0; i < files.size(); i++)  // never pack the archive into itself
    if (files[i] == op) {
      files.erase(files.begin() + i);
      names.erase(names.begin() + i);
      break;
    }
  if (files.empty()) {
    o.print("zip: nothing to add\r\n");
    return 1;
  }
  File zf = vfs::open(op, "w");
  if (!zf) {
    o.printf("zip: cannot create %s\r\n", out);
    return 1;
  }

  std::vector<ZipRec> recs;
  uint32_t offset = 0;
  bool ok = true;
  for (size_t i = 0; i < files.size() && ok; i++) {
    File in = vfs::open(files[i], "r");
    if (!in) {
      o.printf("  cannot read %s\r\n", names[i].c_str());
      continue;
    }
    uint32_t size = in.size(), crc = 0;
    uint8_t buf[1024];
    int n;
    while ((n = in.read(buf, sizeof(buf))) > 0) crc = crc32_update(crc, buf, n);  // first pass: CRC

    const String& nm = names[i];
    uint8_t lh[30] = {};
    wr32(lh, 0x04034b50);
    wr16(lh + 4, 20);        // version needed
    wr16(lh + 6, 0);         // flags
    wr16(lh + 8, 0);         // method 0 (stored)
    wr16(lh + 10, 0);        // time
    wr16(lh + 12, 0x21);     // date (1980-01-01)
    wr32(lh + 14, crc);
    wr32(lh + 18, size);     // compressed = uncompressed
    wr32(lh + 22, size);
    wr16(lh + 26, nm.length());
    wr16(lh + 28, 0);
    if (!write_all(zf, lh, 30) || !write_all(zf, (const uint8_t*)nm.c_str(), nm.length())) {
      ok = false;
    }
    in.seek(0);
    while (ok && (n = in.read(buf, sizeof(buf))) > 0)  // second pass: the data
      if (!write_all(zf, buf, n)) ok = false;
    in.close();
    recs.push_back({nm, crc, size, offset});
    offset += 30 + nm.length() + size;
    o.printf("  adding: %s (stored)\r\n", nm.c_str());
  }

  uint32_t cd_start = offset, cd_size = 0;
  for (auto& r : recs) {  // central directory
    uint8_t ch[46] = {};
    wr32(ch, 0x02014b50);
    wr16(ch + 4, 20);
    wr16(ch + 6, 20);
    wr16(ch + 10, 0);  // method stored
    wr16(ch + 12, 0);
    wr16(ch + 14, 0x21);
    wr32(ch + 16, r.crc);
    wr32(ch + 20, r.size);
    wr32(ch + 24, r.size);
    wr16(ch + 28, r.name.length());
    wr32(ch + 42, r.offset);
    if (!write_all(zf, ch, 46) || !write_all(zf, (const uint8_t*)r.name.c_str(), r.name.length()))
      ok = false;
    cd_size += 46 + r.name.length();
  }
  uint8_t eocd[22] = {};
  wr32(eocd, 0x06054b50);
  wr16(eocd + 8, recs.size());
  wr16(eocd + 10, recs.size());
  wr32(eocd + 12, cd_size);
  wr32(eocd + 16, cd_start);
  if (!write_all(zf, eocd, 22)) ok = false;
  zf.close();

  if (!ok) {
    o.print("zip: write failed (disk full?)\r\n");
    const char* e;
    vfs::remove_file(op, &e);
    return 1;
  }
  o.printf("zip: wrote %u file%s to %s\r\n", (unsigned)recs.size(), recs.size() == 1 ? "" : "s", out);
  return 0;
}
