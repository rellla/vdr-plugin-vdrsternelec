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
#include "sha256.h"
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
         std::string h = Sha256File(full.c_str());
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
  // "<sha256>  <path>", like sha256sum
  Hashes.clear();
  std::vector<std::string> lines;
  if (!ReadLines(FileName, lines))
     return false;
  for (size_t i = 0; i < lines.size(); i++) {
      if (lines[i].size() > 66 && lines[i].compare(64, 2, "  ") == 0)
         Hashes[lines[i].substr(66)] = lines[i].substr(0, 64);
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

int UpdateSampleReport(const std::string &SampleDir, const std::string &WorkDir)
{
  tSampleHashes now;
  if (!ScanSamples(SampleDir, now))
     return 0; // no samples (yet)
  cReportLock lock;
  std::string manifest = WorkDir + "/samples.manifest";
  tSampleHashes before;
  bool known = ReadSampleHashes(manifest, before);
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
  std::string h = Sha256File(file.c_str());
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

bool TakeOverSample(const std::string &SampleDir, const std::string &ConfigDir, const std::string &Path, std::string &Error)
{
  if (!SafePath(Path)) {
     Error = "invalid path " + Path;
     return false;
     }
  std::string src = SampleDir + "/" + Path;
  std::string dst = ConfigDir + "/" + Path;
  if (!MakeParents(ConfigDir, Path)) {
     Error = dst + ": " + strerror(errno);
     return false;
     }
  FILE *in = fopen(src.c_str(), "rb");
  if (!in) {
     Error = src + ": " + strerror(errno);
     return false;
     }
  struct stat st;
  mode_t mode = fstat(fileno(in), &st) == 0 ? (st.st_mode & 0777) : 0644;
  std::string tmp = dst + ".vdrsternelec-tmp";
  FILE *out = fopen(tmp.c_str(), "wb");
  if (!out) {
     Error = tmp + ": " + strerror(errno);
     fclose(in);
     return false;
     }
  char buf[65536];
  size_t n;
  bool ok = true;
  while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
        if (fwrite(buf, 1, n, out) != n) {
           ok = false;
           break;
           }
  ok = !ferror(in) && ok;
  fclose(in);
  ok = fclose(out) == 0 && ok;
  if (ok)
     chmod(tmp.c_str(), mode);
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

std::string SampleDiff(const std::string &SampleDir, const std::string &ConfigDir, const std::string &Path)
{
  if (!SafePath(Path))
     return "";
  std::string sample, config;
  if (!ReadText(SampleDir + "/" + Path, sample))
     return "(sample not found)\n";
  if (sample.find('\0') != std::string::npos)
     return "(binary file)\n";
  if (!ReadText(ConfigDir + "/" + Path, config))
     return sample; // not configured: the whole sample
  if (config.find('\0') != std::string::npos)
     return "(binary file)\n";
  std::string d = TextDiff(config, sample);
  return d.empty() ? "(no differences)\n" : d;
}
