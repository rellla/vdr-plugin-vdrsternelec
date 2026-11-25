/*
 * vdrsternelec - A VDR plugin to update VDR*ELEC systems
 *
 * Copyright (C) 2026 Andreas Baierl <ichgeh@imkreisrum.de>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * samples.h: Changes of the sample configuration (vdropt-sample)
 *
 * VDR*ELEC extracts its sample configuration to /storage/.config/vdropt-sample
 * with every update (and with install.sh -i). The checksums of the samples
 * are kept in a manifest, so new and changed sample files can be reported
 * when the samples change. This doesn't depend on VDR.
 */

#ifndef __VDRSTERNELEC_SAMPLES_H
#define __VDRSTERNELEC_SAMPLES_H

#include <map>
#include <string>
#include <vector>

typedef std::map<std::string, std::string> tSampleHashes; ///< relative path -> SHA-256

struct cSampleChange {
  std::string path;    ///< relative to the sample directory, e.g. "conf.d/live.conf"
  bool added;          ///< new sample file (otherwise changed)
  std::string oldHash; ///< checksum of the previous sample, empty if added
  std::string newHash; ///< checksum of the current sample
  cSampleChange(void) : added(false) {}
  };

enum eSampleUserState {
  suMissing,   ///< not in the configuration
  suSame,      ///< the configuration already has the new sample
  suUnchanged, ///< the configuration has the previous sample (not changed by the user)
  suModified,  ///< changed by the user
  };

bool ExcludedSample(const std::string &Path);
  ///< Files VDR*ELEC updates itself (vdrsternupgrade.sh: the live plugin's
  ///< web files, epg.dat), so they are not reported.
bool ScanSamples(const std::string &Dir, tSampleHashes &Hashes);
  ///< Checksums of all regular files below Dir (without excluded ones).
std::vector<cSampleChange> CompareSamples(const tSampleHashes &Old, const tSampleHashes &New);
  ///< New and changed files (removed ones are not reported), sorted by path.
std::vector<cSampleChange> MergeSampleChanges(const std::vector<cSampleChange> &Report, const std::vector<cSampleChange> &Changes);
  ///< Adds Changes to a report that hasn't been seen yet. For files in both,
  ///< the older state is kept as the previous sample.

bool ReadSampleHashes(const std::string &FileName, tSampleHashes &Hashes);
bool WriteSampleHashes(const std::string &FileName, const tSampleHashes &Hashes);
bool ReadSampleReport(const std::string &FileName, std::vector<cSampleChange> &Report);
bool WriteSampleReport(const std::string &FileName, const std::vector<cSampleChange> &Report);

int UpdateSampleReport(const std::string &SampleDir, const std::string &WorkDir);
  ///< Compares the samples with the manifest in WorkDir and adds the changes to
  ///< the report. The first time, only the manifest is created. Returns the
  ///< number of new changes, -1 on errors.
std::vector<cSampleChange> SampleReport(const std::string &WorkDir);
void RemoveFromSampleReport(const std::string &WorkDir, const std::string &Path);
  ///< Path empty: removes all.

int SampleUserState(const cSampleChange &Change, const std::string &ConfigDir);
bool TakeOverSample(const std::string &SampleDir, const std::string &ConfigDir, const std::string &Path, std::string &Error);
  ///< Copies the sample file into the configuration.

std::string TextDiff(const std::string &Old, const std::string &New, int Context = 2);
  ///< Line based differences ("- " removed, "+ " added, "  " context), empty
  ///< if equal.
std::string SampleDiff(const std::string &SampleDir, const std::string &ConfigDir, const std::string &Path);
  ///< The differences between the configured file and the sample, or the
  ///< sample if there is no configured file.

#endif //__VDRSTERNELEC_SAMPLES_H
