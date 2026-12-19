// Telling which game a source holds: its executable's identity, then the
// hashes of its archive tables.

#pragma once

#include "launcher/known_builds.h"
#include "launcher/source.h"
#include "launcher/xex_identity.h"

#include <span>
#include <string>

namespace launcher {

struct Identified {
  const KnownBuild* build = nullptr;
  XexIdentity executable;
};

// False with a message naming the file that didn't match.
bool Identify(Source& source, std::span<const KnownBuild> builds, Identified& out,
              std::string& error);

// SHA-256 of a whole file, hex. Empty on a read error.
std::string Sha256Of(Source& source, const SourceFile& file);

}  // namespace launcher
