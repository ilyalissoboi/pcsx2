// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Defs.h"

#include <string>
#include <string_view>
#include <vector>

namespace GitHubUpdater
{
	struct ReleaseInfo
	{
		std::string tag_name;
		std::string published_at;
		std::string body;
		std::string asset_name;
		std::string download_url;
		u64 download_size = 0;
	};

	struct CommitEntry
	{
		std::string message;
		std::string author;
	};

	struct ChangeList
	{
		std::vector<CommitEntry> commits;
		bool breaks_save_states = false;
		bool increases_settings_version = false;
	};

	enum class SelectResult
	{
		UpdateAvailable,
		UpToDate,
		Skipped,
		NoMatchingRelease,
		ParseError,
	};

	std::string BuildReleasesUrl(std::string_view repo, u32 per_page = 10);
	std::string BuildCompareUrl(std::string_view repo, std::string_view base_ref, std::string_view head_ref);
	std::string BuildReleasesPageUrl(std::string_view repo);

	// Scans a GitHub `/releases` JSON array (newest-first) for the newest non-draft,
	// non-prerelease release containing an asset whose name ends with `asset_suffix`
	// (excluding `-symbols` archives).
	//
	// If `current_version` is encountered before a newer release with a matching asset
	// (for example, while a newer release's macOS build is still uploading), returns
	// `UpToDate` rather than offering an older release.
	SelectResult SelectLatestRelease(
		std::string_view json,
		std::string_view asset_suffix,
		std::string_view current_version,
		std::string_view last_skipped_version,
		ReleaseInfo* out,
		std::string* error);

	// Parses a GitHub `/compare/<base>...<head>` JSON response into commit summaries
	// and compatibility warning flags.
	bool ParseCompareJson(std::string_view json, ChangeList* out, std::string* error);
} // namespace GitHubUpdater
