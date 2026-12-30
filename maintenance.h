/*
 * vdrsternelec - A VDR plugin to update VDR*ELEC systems
 *
 * Copyright (C) 2026 Andreas Baierl <ichgeh@imkreisrum.de>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * maintenance.h: Backups, restore, images for rollback, addons and system functions
 */

#ifndef __VDRSTERNELEC_MAINTENANCE_H
#define __VDRSTERNELEC_MAINTENANCE_H

#include "samples.h"
#include <string>
#include <time.h>
#include <vector>

// --- Commands ----------------------------------------------------------------------

int RunCommand(const std::vector<std::string> &Argv, std::string *Output = NULL, size_t MaxOutput = 65536);
  ///< Runs a program (without shell) and returns its exit code, -1 on errors.
std::string SystemPath(const std::string &Path);
  ///< Path of a system file (RootDir + Path, for tests).
std::string SampleDir(void);
  ///< /storage/.config/vdropt-sample
bool SampleHashes(tSampleHashes &Hashes, std::string &Error);
  ///< Checksums of the samples in the image's sample zips (not vdropt-sample,
  ///< install.sh -C copies the configuration into it).
bool ReadSample(const std::string &Path, std::string &Content, int &Mode, std::string &Error);
  ///< Extracts one sample from the image's sample zips.
std::string ConfigDir(void);
  ///< /storage/.config/vdropt

// --- Backups -------------------------------------------------------------------------

enum eBackupScope { bsVdr, bsConfig, bsScopes };

struct cBackupInfo {
  std::string file;        ///< full path of the archive
  time_t created;
  std::string reason;      ///< "manual" or the name of the update
  std::string fromVersion; ///< system version at the time of the backup
  std::string paths;       ///< archived paths (relative to /), space separated
  long long size;
  cBackupInfo(void) : created(0), size(-1) {}
  };

bool CreateBackup(const std::string &Dir, int Scope, const std::string &Reason, const std::string &FromVersion, cBackupInfo &Info, std::string &Error);
std::vector<cBackupInfo> ListBackups(const std::string &Dir);
  ///< Newest first.
void PruneBackups(const std::string &Dir, int Keep);
bool DeleteBackup(const cBackupInfo &Info);

bool StartRestore(const cBackupInfo &Backup, bool Reboot, const std::string &WorkDir, const std::string &KeepFile, std::string &Error);
  ///< Restores the backup in a separate process: VDR is stopped first (so it
  ///< doesn't overwrite the restored files when it exits), then the archived
  ///< paths are replaced, then VDR is started again (or the system rebooted).
  ///< KeepFile (the plugin's state file) is kept as it is.

// --- Images for rollback ---------------------------------------------------------------

bool KeepImage(const std::string &File, const std::string &Sha256, const std::string &Dir, int Count, std::string &Error);
  ///< Stores a (hard link to a) downloaded update file in Dir, together with its
  ///< checksum, and keeps only the Count newest ones.

// --- Addons ----------------------------------------------------------------------------

std::string AddonTargetDir(const std::string &Id);
  ///< Directory the addon is extracted into (it contains the folder Id).
bool AddonInstalled(const std::string &Id);
  ///< Also as service.<Id>, see AddonIds().
std::vector<std::string> AddonIds(const std::string &Id);
  ///< The possible ids of an addon: VDR*ELEC's GitHub workflow removes
  ///< "service." from the names of the release files, so <Id> may also be
  ///< service.<Id>.
std::string InstalledAddonId(const std::string &Id);
  ///< The id of the installed addon (Id or service.<Id>), Id if none is.
bool AddonWanted(const std::string &Id);
  ///< Installed addons, and the CEF runtime if cefbrowser is installed (since
  ///< VDR*ELEC split it off, cefbrowser needs it as a separate addon).
bool IsDriverAddon(const std::string &Id);
  ///< Kernel driver addons (driver.*) have to match the kernel, so they are
  ///< installed before rebooting into the new version.
bool CheckArchive(const std::string &File, const std::string &Id, std::string &Error);
  ///< All entries of the archive must be inside the folder Id.
bool CheckAddonArchive(const std::string &File, const std::string &Id, std::string &RealId, std::string &Error);
  ///< CheckArchive() with the possible ids of the addon (AddonIds()), RealId
  ///< returns the one of the archive.
bool InstallAddon(const std::string &File, const std::string &Id, std::string &Error);
  ///< cefbrowser and its CEF runtime are installed with install.sh (-c, -R),
  ///< which also links cefbrowser to its runtime and updates its service.
  ///< A Kodi addon replaces the installed version as a whole.
bool KodiAddonWithScript(const std::string &Id);
  ///< A new Kodi addon is installed with install.sh -a, if it can do that: new
  ///< addons are disabled in Kodi, install.sh starts Kodi to enable them and
  ///< stops VDR meanwhile.
bool InstallKodiAddonDetached(const std::string &File, const std::string &Id, const std::string &WorkDir, std::string &Error);
  ///< Runs install.sh -a File outside of VDR's service and returns at once.
  ///< File is moved to WorkDir.
bool KodiAddonResult(const std::string &WorkDir, std::string &Id, bool &Ok, std::string &Log);
  ///< Returns the result of InstallKodiAddonDetached() once, after it finished.

// --- System functions (install.sh) ---------------------------------------------------

enum eSystemAction { saBootVdr, saBootKodi, saWeb, saTriggerhappy, saVtuner, saSamples, saMerge, saActions };

std::string SystemActionCommand(int Action);
  ///< "install.sh -b vdr" etc., for messages and logs.
bool InstallScriptAvailable(void);
std::string BootTarget(void);
  ///< START_PRG from /storage/.profile ("vdr", "kodi"), empty if not set.
bool CefbrowserInstalled(void);
  ///< Precondition for saWeb.
bool VtunerAvailable(void);
  ///< vtuner-ng is not built for every device (e.g. not for 32 bit ARM with
  ///< LibreELEC), saVtuner needs its sample start script.
bool SystemActionDone(int Action);
  ///< True if the result of the action is present (web components or
  ///< triggerhappy installed, sample configuration extracted, boot target set).
int RunSystemAction(int Action, const std::string &WorkDir, std::string &Output, std::string &Error);
  ///< Runs install.sh with the option for Action and waits for it. install.sh
  ///< runs in its own systemd unit, because some options may stop VDR (e.g.
  ///< -i restarts VDRCoreELEC.service, which switches to Kodi if that is the
  ///< boot target). The output is also stored in WorkDir/install.log.
  ///< Returns the exit code of install.sh, -1 if it couldn't be run.
std::string SystemActionLog(const std::string &WorkDir);
bool KodiSwitchAvailable(void);
bool SwitchToKodi(std::string &Error);
  ///< Requests VDR*ELEC's switch to Kodi (switch_kodi_vdr.path): VDR is stopped
  ///< (or detached, if the output plugin supports it) and Kodi is started.
bool RestartVdr(const std::string &WorkDir, std::string &Error);
  ///< Restarts VDR (VdrStopCommand, VdrStartCommand) outside of VDR's service.
  ///< Output of the last run.

#endif //__VDRSTERNELEC_MAINTENANCE_H
