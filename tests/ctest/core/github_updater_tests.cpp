// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "GitHubUpdater.h"

#include <gtest/gtest.h>
#include <string>

TEST(GitHubUpdater, BuildsExpectedGitHubUrls)
{
	EXPECT_EQ(GitHubUpdater::BuildReleasesUrl("ilyalissoboi/pcsx2"),
		"https://api.github.com/repos/ilyalissoboi/pcsx2/releases?per_page=10");
	EXPECT_EQ(GitHubUpdater::BuildReleasesUrl("ilyalissoboi/pcsx2", 5),
		"https://api.github.com/repos/ilyalissoboi/pcsx2/releases?per_page=5");
	EXPECT_EQ(GitHubUpdater::BuildCompareUrl("ilyalissoboi/pcsx2", "abc1234", "v2.9.200-sc1"),
		"https://api.github.com/repos/ilyalissoboi/pcsx2/compare/abc1234...v2.9.200-sc1");
	EXPECT_EQ(GitHubUpdater::BuildReleasesPageUrl("ilyalissoboi/pcsx2"),
		"https://github.com/ilyalissoboi/pcsx2/releases");
}

TEST(GitHubUpdater, SelectsNewestStableAssetAndSkipsDraftsPrereleasesAndSymbols)
{
	const char* json = R"([
		{
			"tag_name": "v2.9.202-sc1",
			"draft": true,
			"prerelease": false,
			"published_at": "2026-11-30T10:00:00Z",
			"assets": [
				{"name": "pcsx2-v2.9.202-sc1-windows-x64-Qt.7z", "browser_download_url": "https://example.invalid/draft.7z", "size": 100}
			]
		},
		{
			"tag_name": "v2.9.201-sc1",
			"draft": false,
			"prerelease": true,
			"published_at": "2026-11-29T10:00:00Z",
			"assets": [
				{"name": "pcsx2-v2.9.201-sc1-windows-x64-Qt.7z", "browser_download_url": "https://example.invalid/pre.7z", "size": 100}
			]
		},
		{
			"tag_name": "v2.9.200-sc1",
			"draft": false,
			"prerelease": false,
			"published_at": "2026-11-28T12:34:56Z",
			"body": "Fork release notes",
			"assets": [
				{"name": "pcsx2-v2.9.200-sc1-windows-x64-Qt-symbols.7z", "browser_download_url": "https://example.invalid/sym.7z", "size": 500},
				{"name": "pcsx2-v2.9.200-sc1-windows-x64-Qt.7z", "browser_download_url": "https://github.com/ilyalissoboi/pcsx2/releases/download/v2.9.200-sc1/pcsx2-v2.9.200-sc1-windows-x64-Qt.7z", "size": 52428800},
				{"name": "pcsx2-v2.9.200-sc1-macos-Qt.tar.xz", "browser_download_url": "https://github.com/ilyalissoboi/pcsx2/releases/download/v2.9.200-sc1/pcsx2-v2.9.200-sc1-macos-Qt.tar.xz", "size": 41943040}
			]
		}
	])";

	GitHubUpdater::ReleaseInfo info;
	std::string error;
	const auto result = GitHubUpdater::SelectLatestRelease(
		json, "-windows-x64-Qt.7z", "v2.9.147-sc3", "", &info, &error);

	ASSERT_EQ(result, GitHubUpdater::SelectResult::UpdateAvailable) << error;
	EXPECT_EQ(info.tag_name, "v2.9.200-sc1");
	EXPECT_EQ(info.published_at, "2026-11-28T12:34:56Z");
	EXPECT_EQ(info.body, "Fork release notes");
	EXPECT_EQ(info.asset_name, "pcsx2-v2.9.200-sc1-windows-x64-Qt.7z");
	EXPECT_EQ(info.download_url, "https://github.com/ilyalissoboi/pcsx2/releases/download/v2.9.200-sc1/pcsx2-v2.9.200-sc1-windows-x64-Qt.7z");
	EXPECT_EQ(info.download_size, 52428800u);
}

TEST(GitHubUpdater, TwoStepMacOSPublishSkipsIncompleteReleaseWithoutDowngrading)
{
	// v2.9.201-sc1 has Windows + Flatpak published, macOS not uploaded yet.
	// v2.9.200-sc1 has macOS.
	const char* json = R"([
		{
			"tag_name": "v2.9.201-sc1",
			"draft": false,
			"prerelease": false,
			"published_at": "2026-11-30T10:00:00Z",
			"assets": [
				{"name": "pcsx2-v2.9.201-sc1-windows-x64-Qt.7z", "browser_download_url": "https://example.invalid/win201.7z", "size": 1000},
				{"name": "pcsx2-v2.9.201-sc1-linux-flatpak-x64-Qt.flatpak", "browser_download_url": "https://example.invalid/fp201.flatpak", "size": 1000}
			]
		},
		{
			"tag_name": "v2.9.200-sc1",
			"draft": false,
			"prerelease": false,
			"published_at": "2026-11-28T10:00:00Z",
			"assets": [
				{"name": "pcsx2-v2.9.200-sc1-macos-Qt.tar.xz", "browser_download_url": "https://example.invalid/mac200.tar.xz", "size": 2000}
			]
		},
		{
			"tag_name": "v2.9.147-sc3",
			"draft": false,
			"prerelease": false,
			"published_at": "2026-11-20T10:00:00Z",
			"assets": [
				{"name": "pcsx2-v2.9.147-sc3-macos-Qt.tar.xz", "browser_download_url": "https://example.invalid/mac147.tar.xz", "size": 1500}
			]
		}
	])";

	// macOS user on older build gets v2.9.200-sc1 cleanly.
	GitHubUpdater::ReleaseInfo info;
	std::string error;
	EXPECT_EQ(GitHubUpdater::SelectLatestRelease(json, "-macos-Qt.tar.xz", "v2.9.147-sc3", "", &info, &error),
		GitHubUpdater::SelectResult::UpdateAvailable);
	EXPECT_EQ(info.tag_name, "v2.9.200-sc1");
	EXPECT_EQ(info.download_url, "https://example.invalid/mac200.tar.xz");

	// macOS user already on v2.9.200-sc1 is UpToDate (never downgrades to v2.9.147-sc3).
	EXPECT_EQ(GitHubUpdater::SelectLatestRelease(json, "-macos-Qt.tar.xz", "v2.9.200-sc1", "", &info, &error),
		GitHubUpdater::SelectResult::UpToDate);
}

TEST(GitHubUpdater, RespectsUpToDateAndSkippedVersion)
{
	const char* json = R"([
		{
			"tag_name": "v2.9.200-sc1",
			"draft": false,
			"prerelease": false,
			"assets": [
				{"name": "pcsx2-v2.9.200-sc1-windows-x64-Qt.7z", "browser_download_url": "https://example.invalid/win.7z", "size": 1234}
			]
		}
	])";

	GitHubUpdater::ReleaseInfo info;
	std::string error;
	EXPECT_EQ(GitHubUpdater::SelectLatestRelease(json, "-windows-x64-Qt.7z", "v2.9.200-sc1", "", &info, &error),
		GitHubUpdater::SelectResult::UpToDate);
	EXPECT_EQ(GitHubUpdater::SelectLatestRelease(json, "-windows-x64-Qt.7z", "v2.9.147-sc3", "v2.9.200-sc1", &info, &error),
		GitHubUpdater::SelectResult::Skipped);
}

TEST(GitHubUpdater, RejectsNonHttpsZeroSizeAndMalformedResponses)
{
	GitHubUpdater::ReleaseInfo info;
	std::string error;

	const char* bad_assets = R"([
		{
			"tag_name": "v2.9.200-sc1",
			"draft": false,
			"prerelease": false,
			"assets": [
				{"name": "pcsx2-v2.9.200-sc1-windows-x64-Qt.7z", "browser_download_url": "http://insecure.invalid/win.7z", "size": 1234},
				{"name": "pcsx2-v2.9.200-sc1-windows-x64-Qt.7z", "browser_download_url": "https://example.invalid/empty.7z", "size": 0}
			]
		}
	])";
	EXPECT_EQ(GitHubUpdater::SelectLatestRelease(bad_assets, "-windows-x64-Qt.7z", "v2.9.147-sc3", "", &info, &error),
		GitHubUpdater::SelectResult::NoMatchingRelease);

	EXPECT_EQ(GitHubUpdater::SelectLatestRelease("not json", "-windows-x64-Qt.7z", "v2.9.147-sc3", "", &info, &error),
		GitHubUpdater::SelectResult::ParseError);

	const char* rate_limit = R"({"message": "API rate limit exceeded for 1.2.3.4"})";
	EXPECT_EQ(GitHubUpdater::SelectLatestRelease(rate_limit, "-windows-x64-Qt.7z", "v2.9.147-sc3", "", &info, &error),
		GitHubUpdater::SelectResult::ParseError);
	EXPECT_NE(error.find("API rate limit exceeded"), std::string::npos);
}

TEST(GitHubUpdater, ParsesCompareCommitsAndWarningTags)
{
	const char* json = R"({
		"commits": [
			{
				"commit": {
					"message": "GS: Fix thing\n\nDetailed body with [SAVEVERSION+] marker",
					"author": {"name": "Alice"}
				}
			},
			{
				"commit": {
					"message": "Settings: Bump [SETTINGSVERSION+]\r\nMore text",
					"author": {"name": "Bob"}
				}
			}
		]
	})";

	GitHubUpdater::ChangeList changes;
	std::string error;
	ASSERT_TRUE(GitHubUpdater::ParseCompareJson(json, &changes, &error)) << error;
	ASSERT_EQ(changes.commits.size(), 2u);
	EXPECT_EQ(changes.commits[0].message, "GS: Fix thing");
	EXPECT_EQ(changes.commits[0].author, "Alice");
	EXPECT_EQ(changes.commits[1].message, "Settings: Bump [SETTINGSVERSION+]");
	EXPECT_EQ(changes.commits[1].author, "Bob");
	EXPECT_TRUE(changes.breaks_save_states);
	EXPECT_TRUE(changes.increases_settings_version);

	EXPECT_FALSE(GitHubUpdater::ParseCompareJson("{}", &changes, &error));
	EXPECT_FALSE(GitHubUpdater::ParseCompareJson("[]", &changes, &error));
}
