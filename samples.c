/*
 * vdrsternelec - A VDR plugin to update VDR*ELEC systems
 *
 * Copyright (C) 2026 Andreas Baierl <ichgeh@imkreisrum.de>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * samples.c: Changes of the sample configuration (vdropt-sample)
 */

#include "samples.h"
#include <algorithm>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <set>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_DIFF_LINES 1500
#define MAX_TEXT_SIZE  (1024 * 1024)

// the report is changed by the updater thread and the OSD
static pthread_mutex_t reportMutex = PTHREAD_MUTEX_INITIALIZER;

class cReportLock {
public:
  cReportLock(void) { pthread_mutex_lock(&reportMutex); }
  ~cReportLock() { pthread_mutex_unlock(&reportMutex); }
  };

// --- Checksums -------------------------------------------------------------------------
// CRC-32 and size, as in the directory of a zip file, so samples in zips can be
// compared without extracting them.

static unsigned long Crc32(unsigned long Crc, const unsigned char *Data, size_t Length)
{
  static unsigned long table[256];
  static bool init = false;
  if (!init) {
     for (unsigned long i = 0; i < 256; i++) {
         unsigned long c = i;
         for (int k = 0; k < 8; k++)
             c = (c & 1) ? 0xEDB88320UL ^ (c >> 1) : c >> 1;
         table[i] = c;
         }
     init = true;
     }
  Crc = ~Crc & 0xFFFFFFFFUL;
  for (size_t i = 0; i < Length; i++)
      Crc = table[(Crc ^ Data[i]) & 0xFF] ^ (Crc >> 8);
  return ~Crc & 0xFFFFFFFFUL;
}

std::string SampleChecksum(unsigned long Crc, long long Size)
{
  char buf[64];
  snprintf(buf, sizeof(buf), "%08lx:%lld", Crc & 0xFFFFFFFFUL, Size);
  return buf;
}

std::string TextChecksum(const std::string &Data)
{
  return SampleChecksum(Crc32(0, (const unsigned char *)Data.data(), Data.size()), Data.size());
}

std::string FileChecksum(const std::string &FileName)
{
  FILE *f = fopen(FileName.c_str(), "rb");
  if (!f)
     return "";
  unsigned char buf[65536];
  unsigned long crc = 0;
  long long size = 0;
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        crc = Crc32(crc, buf, n);
        size += n;
        }
  bool ok = !ferror(f);
  fclose(f);
  return ok ? SampleChecksum(crc, size) : "";
}

// --- Zip directory ---------------------------------------------------------------------

static unsigned int Get16(const unsigned char *p) { return p[0] | (p[1] << 8); }
static unsigned long Get32(const unsigned char *p) { return (unsigned long)p[0] | ((unsigned long)p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24); }

bool ReadZipDirectory(const std::string &Zip, std::vector<cZipEntry> &Entries, std::string &Error)
{
  Entries.clear();
  FILE *f = fopen(Zip.c_str(), "rb");
  if (!f) {
     Error = Zip + ": " + strerror(errno);
     return false;
     }
  // the end of central directory record is at most 64 KB + 22 bytes from the end
  std::vector<unsigned char> tail;
  bool ok = fseek(f, 0, SEEK_END) == 0;
  long size = ok ? ftell(f) : -1;
  long tailSize = size < 65536 + 22 ? size : 65536 + 22;
  if (size < 22 || fseek(f, size - tailSize, SEEK_SET) != 0) {
     fclose(f);
     Error = Zip + ": not a zip file";
     return false;
     }
  tail.resize(tailSize);
  ok = fread(&tail[0], 1, tailSize, f) == size_t(tailSize);
  long eocd = -1;
  for (long i = tailSize - 22; ok && i >= 0; i--)
      if (Get32(&tail[i]) == 0x06054b50UL) {
         eocd = i;
         break;
         }
  if (eocd < 0) {
     fclose(f);
     Error = Zip + ": not a zip file";
     return false;
     }
  unsigned long count = Get16(&tail[eocd + 10]);
  unsigned long dirSize = Get32(&tail[eocd + 12]);
  unsigned long dirOffset = Get32(&tail[eocd + 16]);
  std::vector<unsigned char> dir(dirSize + 1);
  if (dirOffset + dirSize > (unsigned long)size || fseek(f, dirOffset, SEEK_SET) != 0 || fread(&dir[0], 1, dirSize, f) != dirSize) {
     fclose(f);
     Error = Zip + ": invalid zip directory";
     return false;
     }
  fclose(f);
  size_t pos = 0;
  for (unsigned long i = 0; i < count; i++) {
      if (pos + 46 > dirSize || Get32(&dir[pos]) != 0x02014b50UL) {
         Error = Zip + ": invalid zip directory";
         return false;
         }
      const unsigned char *p = &dir[pos];
      unsigned int nameLen = Get16(p + 28), extraLen = Get16(p + 30), commentLen = Get16(p + 32);
      if (pos + 46 + nameLen > dirSize) {
         Error = Zip + ": invalid zip directory";
         return false;
         }
      cZipEntry e;
      e.name.assign((const char *)p + 46, nameLen);
      e.crc = Get32(p + 16);
      e.size = Get32(p + 24);
      unsigned int host = p[5];
      unsigned long mode = Get32(p + 38) >> 16;
      // unix: regular files only (no directories, no symbolic links)
      e.regular = !e.name.empty() && e.name[e.name.size() - 1] != '/' && (host != 3 || (mode & S_IFMT) == 0 || S_ISREG(mode));
      e.mode = (host == 3 && mode) ? (mode & 0777) : 0644;
      Entries.push_back(e);
      pos += 46 + nameLen + extraLen + commentLen;
      }
  return true;
}

static bool EndsWith(const std::string &s, const std::string &End)
{
  return s.size() >= End.size() && s.compare(s.size() - End.size(), End.size(), End) == 0;
}

bool ExcludedSample(const std::string &Path)
{
  // updated by vdrsternupgrade.sh with every update
  return Path.compare(0, 13, "plugins/live/") == 0 || Path == "epg.dat" || EndsWith(Path, "/epg.dat");
}

static void Scan(const std::string &Dir, const std::string &Rel, tSampleHashes &Hashes, int Depth)
{
  if (Depth > 16)
     return;
  DIR *d = opendir((Dir + (Rel.empty() ? "" : "/" + Rel)).c_str());
  if (!d)
     return;
  std::vector<std::string> names;
  struct dirent *e;
  while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
           names.push_back(e->d_name);
        }
  closedir(d);
  for (size_t i = 0; i < names.size(); i++) {
      std::string rel = Rel.empty() ? names[i] : Rel + "/" + names[i];
      std::string full = Dir + "/" + rel;
      struct stat st;
      if (lstat(full.c_str(), &st) != 0)
         continue;
      if (S_ISDIR(st.st_mode))
         Scan(Dir, rel, Hashes, Depth + 1);
      else if (S_ISREG(st.st_mode) && !ExcludedSample(rel)) {
         std::string h = FileChecksum(full);
         if (!h.empty())
            Hashes[rel] = h;
         }
      }
}

bool ScanSamples(const std::string &Dir, tSampleHashes &Hashes)
{
  Hashes.clear();
  struct stat st;
  if (stat(Dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
     return false;
  Scan(Dir, "", Hashes, 0);
  return true;
}

std::vector<cSampleChange> CompareSamples(const tSampleHashes &Old, const tSampleHashes &New)
{
  std::vector<cSampleChange> v;
  for (tSampleHashes::const_iterator it = New.begin(); it != New.end(); ++it) {
      tSampleHashes::const_iterator o = Old.find(it->first);
      if (o != Old.end() && o->second == it->second)
         continue;
      cSampleChange c;
      c.path = it->first;
      c.added = o == Old.end();
      c.oldHash = c.added ? "" : o->second;
      c.newHash = it->second;
      v.push_back(c);
      }
  return v; // sorted, std::map
}

static bool PathLess(const cSampleChange &a, const cSampleChange &b)
{
  return a.path < b.path;
}

std::vector<cSampleChange> MergeSampleChanges(const std::vector<cSampleChange> &Report, const std::vector<cSampleChange> &Changes)
{
  std::map<std::string, cSampleChange> m;
  for (size_t i = 0; i < Report.size(); i++)
      m[Report[i].path] = Report[i];
  for (size_t i = 0; i < Changes.size(); i++) {
      std::map<std::string, cSampleChange>::iterator it = m.find(Changes[i].path);
      if (it == m.end())
         m[Changes[i].path] = Changes[i];
      else {
         // keep what the user saw as previous sample
         it->second.newHash = Changes[i].newHash;
         if (!it->second.added && it->second.oldHash == it->second.newHash)
            m.erase(it); // changed back
         }
      }
  std::vector<cSampleChange> v;
  for (std::map<std::string, cSampleChange>::const_iterator it = m.begin(); it != m.end(); ++it)
      v.push_back(it->second);
  std::sort(v.begin(), v.end(), PathLess);
  return v;
}

// --- Files -------------------------------------------------------------------------------

static bool WriteFileAtomic(const std::string &FileName, const std::string &Content)
{
  std::string tmp = FileName + ".tmp";
  FILE *f = fopen(tmp.c_str(), "w");
  if (!f)
     return false;
  bool ok = fwrite(Content.data(), 1, Content.size(), f) == Content.size();
  ok = fclose(f) == 0 && ok;
  if (ok)
     ok = rename(tmp.c_str(), FileName.c_str()) == 0;
  if (!ok)
     unlink(tmp.c_str());
  return ok;
}

static bool ReadLines(const std::string &FileName, std::vector<std::string> &Lines)
{
  Lines.clear();
  FILE *f = fopen(FileName.c_str(), "r");
  if (!f)
     return false;
  char buf[4096];
  std::string line;
  while (fgets(buf, sizeof(buf), f)) {
        line += buf;
        if (!line.empty() && line[line.size() - 1] == '\n') {
           line.erase(line.size() - 1);
           Lines.push_back(line);
           line.clear();
           }
        }
  if (!line.empty())
     Lines.push_back(line);
  fclose(f);
  return true;
}

bool ReadSampleHashes(const std::string &FileName, tSampleHashes &Hashes)
{
  // "<checksum>  <path>"
  Hashes.clear();
  std::vector<std::string> lines;
  if (!ReadLines(FileName, lines))
     return false;
  for (size_t i = 0; i < lines.size(); i++) {
      size_t p = lines[i].find("  ");
      if (p != std::string::npos && p > 0 && p + 2 < lines[i].size())
         Hashes[lines[i].substr(p + 2)] = lines[i].substr(0, p);
      }
  return true;
}

bool WriteSampleHashes(const std::string &FileName, const tSampleHashes &Hashes)
{
  std::string s;
  for (tSampleHashes::const_iterator it = Hashes.begin(); it != Hashes.end(); ++it)
      s += it->second + "  " + it->first + "\n";
  return WriteFileAtomic(FileName, s);
}

bool ReadSampleReport(const std::string &FileName, std::vector<cSampleChange> &Report)
{
  // "<+|~> <new sha256> <old sha256 or -> <path>"
  Report.clear();
  std::vector<std::string> lines;
  if (!ReadLines(FileName, lines))
     return false;
  for (size_t i = 0; i < lines.size(); i++) {
      const std::string &l = lines[i];
      if (l.size() < 4 || (l[0] != '+' && l[0] != '~') || l[1] != ' ')
         continue;
      size_t p1 = l.find(' ', 2);
      size_t p2 = p1 == std::string::npos ? p1 : l.find(' ', p1 + 1);
      if (p2 == std::string::npos || p2 + 1 >= l.size())
         continue;
      cSampleChange c;
      c.added = l[0] == '+';
      c.newHash = l.substr(2, p1 - 2);
      c.oldHash = l.substr(p1 + 1, p2 - p1 - 1);
      if (c.oldHash == "-")
         c.oldHash.clear();
      c.path = l.substr(p2 + 1);
      Report.push_back(c);
      }
  return true;
}

bool WriteSampleReport(const std::string &FileName, const std::vector<cSampleChange> &Report)
{
  if (Report.empty())
     return unlink(FileName.c_str()) == 0 || errno == ENOENT;
  std::string s;
  for (size_t i = 0; i < Report.size(); i++) {
      const cSampleChange &c = Report[i];
      s += std::string(c.added ? "+ " : "~ ") + c.newHash + " " + (c.oldHash.empty() ? "-" : c.oldHash) + " " + c.path + "\n";
      }
  return WriteFileAtomic(FileName, s);
}

bool ScanSampleZips(const std::vector<std::string> &Zips, tSampleHashes &Hashes, std::map<std::string, std::string> *Source, std::string &Error)
{
  // in the order VDR*ELEC extracts them, later zips overwrite files
  static const std::string prefix = "storage/.config/vdropt-sample/";
  Hashes.clear();
  for (size_t i = 0; i < Zips.size(); i++) {
      std::vector<cZipEntry> entries;
      if (!ReadZipDirectory(Zips[i], entries, Error))
         return false;
      for (size_t j = 0; j < entries.size(); j++) {
          const cZipEntry &e = entries[j];
          if (e.name.compare(0, prefix.size(), prefix) != 0)
             continue;
          std::string rel = e.name.substr(prefix.size());
          if (rel.empty() || ExcludedSample(rel))
             continue;
          if (!e.regular) {
             Hashes.erase(rel);
             continue;
             }
          Hashes[rel] = SampleChecksum(e.crc, e.size);
          if (Source)
             (*Source)[rel] = Zips[i];
          }
      }
  return true;
}

int UpdateSampleReport(const std::string &SampleDir, const std::string &WorkDir)
{
  tSampleHashes now;
  if (!ScanSamples(SampleDir, now))
     return 0; // no samples (yet)
  return UpdateSampleReport(now, WorkDir);
}

int UpdateSampleReport(const tSampleHashes &Now, const std::string &WorkDir)
{
  const tSampleHashes &now = Now;
  cReportLock lock;
  std::string manifest = WorkDir + "/samples.manifest";
  tSampleHashes before;
  bool known = ReadSampleHashes(manifest, before);
  if (known && !before.empty() && before.begin()->second.find(':') == std::string::npos) {
     // checksums of version 0.7.0 (SHA-256 of vdropt-sample, which may contain
     // the configuration after install.sh -C): start again
     known = false;
     unlink((WorkDir + "/samples.report").c_str());
     }
  int n = 0;
  if (known) {
     std::vector<cSampleChange> changes = CompareSamples(before, now);
     if (!changes.empty()) {
        std::vector<cSampleChange> report;
        ReadSampleReport(WorkDir + "/samples.report", report);
        if (!WriteSampleReport(WorkDir + "/samples.report", MergeSampleChanges(report, changes)))
           return -1;
        n = changes.size();
        }
     }
  if ((!known || n) && !WriteSampleHashes(manifest, now))
     return -1;
  return n;
}

std::vector<cSampleChange> SampleReport(const std::string &WorkDir)
{
  cReportLock lock;
  std::vector<cSampleChange> report;
  ReadSampleReport(WorkDir + "/samples.report", report);
  return report;
}

void RemoveFromSampleReport(const std::string &WorkDir, const std::string &Path)
{
  cReportLock lock;
  std::vector<cSampleChange> report, rest;
  ReadSampleReport(WorkDir + "/samples.report", report);
  if (!Path.empty()) {
     for (size_t i = 0; i < report.size(); i++)
         if (report[i].path != Path)
            rest.push_back(report[i]);
     }
  WriteSampleReport(WorkDir + "/samples.report", rest);
}

// --- Configuration -------------------------------------------------------------------

static bool SafePath(const std::string &Path)
{
  return !Path.empty() && Path[0] != '/' && ("/" + Path + "/").find("/../") == std::string::npos;
}

int SampleUserState(const cSampleChange &Change, const std::string &ConfigDir)
{
  if (!SafePath(Change.path))
     return suMissing;
  std::string file = ConfigDir + "/" + Change.path;
  struct stat st;
  if (stat(file.c_str(), &st) != 0)
     return suMissing;
  std::string h = FileChecksum(file);
  if (h == Change.newHash)
     return suSame;
  if (!Change.oldHash.empty() && h == Change.oldHash)
     return suUnchanged;
  return suModified;
}

static bool MakeParents(const std::string &Dir, const std::string &Rel)
{
  size_t p = 0;
  while ((p = Rel.find('/', p)) != std::string::npos) {
        std::string d = Dir + "/" + Rel.substr(0, p);
        if (mkdir(d.c_str(), 0755) != 0 && errno != EEXIST)
           return false;
        p++;
        }
  return true;
}

bool TakeOverSample(const std::string &Content, int Mode, const std::string &ConfigDir, const std::string &Path, std::string &Error)
{
  if (!SafePath(Path)) {
     Error = "invalid path " + Path;
     return false;
     }
  std::string dst = ConfigDir + "/" + Path;
  if (!MakeParents(ConfigDir, Path)) {
     Error = dst + ": " + strerror(errno);
     return false;
     }
  std::string tmp = dst + ".vdrsternelec-tmp";
  FILE *out = fopen(tmp.c_str(), "wb");
  if (!out) {
     Error = tmp + ": " + strerror(errno);
     return false;
     }
  bool ok = fwrite(Content.data(), 1, Content.size(), out) == Content.size();
  ok = fclose(out) == 0 && ok;
  if (ok)
     chmod(tmp.c_str(), Mode & 0777);
  if (!ok || rename(tmp.c_str(), dst.c_str()) != 0) {
     Error = dst + ": " + strerror(errno);
     unlink(tmp.c_str());
     return false;
     }
  return true;
}

// --- Differences ---------------------------------------------------------------------

static std::vector<std::string> SplitLines(const std::string &s)
{
  std::vector<std::string> v;
  size_t pos = 0;
  while (pos < s.size()) {
        size_t nl = s.find('\n', pos);
        v.push_back(s.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos));
        pos = nl == std::string::npos ? s.size() : nl + 1;
        }
  return v;
}

std::string TextDiff(const std::string &Old, const std::string &New, int Context)
{
  std::vector<std::string> a = SplitLines(Old);
  std::vector<std::string> b = SplitLines(New);
  size_t n = a.size(), m = b.size();
  if (n > MAX_DIFF_LINES || m > MAX_DIFF_LINES)
     return "(too large to compare)\n";
  // longest common subsequence
  std::vector<unsigned short> l((n + 1) * (m + 1), 0);
  for (size_t i = n; i-- > 0; )
      for (size_t j = m; j-- > 0; )
          l[i * (m + 1) + j] = a[i] == b[j] ? l[(i + 1) * (m + 1) + j + 1] + 1 : std::max(l[(i + 1) * (m + 1) + j], l[i * (m + 1) + j + 1]);
  // edit script: ' ' same, '-' only in Old, '+' only in New
  std::vector<std::pair<char, std::string> > ops;
  std::vector<size_t> newLine;
  size_t i = 0, j = 0;
  while (i < n || j < m) {
        if (i < n && j < m && a[i] == b[j]) {
           ops.push_back(std::make_pair(' ', a[i]));
           newLine.push_back(j + 1);
           i++;
           j++;
           }
        else if (i < n && (j >= m || l[(i + 1) * (m + 1) + j] >= l[i * (m + 1) + j + 1])) {
           // removed lines first, like diff -u
           ops.push_back(std::make_pair('-', a[i]));
           newLine.push_back(j + 1);
           i++;
           }
        else {
           ops.push_back(std::make_pair('+', b[j]));
           newLine.push_back(j + 1);
           j++;
           }
        }
  // hunks with context
  std::vector<bool> show(ops.size(), false);
  bool any = false;
  for (size_t k = 0; k < ops.size(); k++) {
      if (ops[k].first == ' ')
         continue;
      any = true;
      size_t from = k > size_t(Context) ? k - Context : 0;
      size_t to = std::min(ops.size(), k + Context + 1);
      for (size_t x = from; x < to; x++)
          show[x] = true;
      }
  if (!any)
     return "";
  std::string out;
  for (size_t k = 0; k < ops.size(); k++) {
      if (!show[k])
         continue;
      if (k == 0 || !show[k - 1]) {
         char buf[64];
         snprintf(buf, sizeof(buf), "@@ %zu @@\n", newLine[k]);
         out += buf;
         }
      out += std::string(1, ops[k].first) + " " + ops[k].second + "\n";
      }
  return out;
}

static bool ReadText(const std::string &FileName, std::string &Text)
{
  Text.clear();
  FILE *f = fopen(FileName.c_str(), "rb");
  if (!f)
     return false;
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && Text.size() < MAX_TEXT_SIZE)
        Text.append(buf, n);
  fclose(f);
  return true;
}

std::string SampleDiff(const std::string &Sample, const std::string &ConfigDir, const std::string &Path)
{
  if (!SafePath(Path))
     return "";
  if (Sample.find('\0') != std::string::npos)
     return "(binary file)\n";
  std::string config;
  if (!ReadText(ConfigDir + "/" + Path, config))
     return Sample; // not configured: the whole sample
  if (config.find('\0') != std::string::npos)
     return "(binary file)\n";
  std::string d = TextDiff(config, Sample);
  return d.empty() ? "(no differences)\n" : d;
}
