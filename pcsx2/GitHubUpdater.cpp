// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "GitHubUpdater.h"

#include "fmt/format.h"
#include "rapidjson/document.h"

namespace
{
	std::string_view GetStringMember(const rapidjson::Value& obj, const char* name)
	{
		const auto it = obj.FindMember(name);
		if (it == obj.MemberEnd() || !it->value.IsString())
			return {};
		return std::string_view(it->value.GetString(), it->value.GetStringLength());
	}

	bool GetBoolMember(const rapidjson::Value& obj, const char* name, bool default_value = false)
	{
		const auto it = obj.FindMember(name);
		if (it == obj.MemberEnd() || !it->value.IsBool())
			return default_value;
		return it->value.GetBool();
	}

	bool ExtractErrorMessage(const rapidjson::Document& doc, std::string* error)
	{
		if (!doc.IsObject())
			return false;

		const std::string_view message = GetStringMember(doc, "message");
		if (message.empty())
			return false;

		if (error)
			*error = std::string(message);
		return true;
	}

	bool IsUsableDownloadUrl(std::string_view url)
	{
		return url.starts_with("https://");
	}
} // namespace

std::string GitHubUpdater::BuildReleasesUrl(std::string_view repo, u32 per_page)
{
	return fmt::format("https://api.github.com/repos/{}/releases?per_page={}", repo, per_page);
}

std::string GitHubUpdater::BuildCompareUrl(std::string_view repo, std::string_view base_ref, std::string_view head_ref)
{
	return fmt::format("https://api.github.com/repos/{}/compare/{}...{}", repo, base_ref, head_ref);
}

std::string GitHubUpdater::BuildReleasesPageUrl(std::string_view repo)
{
	return fmt::format("https://github.com/{}/releases", repo);
}

GitHubUpdater::SelectResult GitHubUpdater::SelectLatestRelease(
	std::string_view json,
	std::string_view asset_suffix,
	std::string_view current_version,
	std::string_view last_skipped_version,
	ReleaseInfo* out,
	std::string* error)
{
	if (asset_suffix.empty())
	{
		if (error)
			*error = "Release asset suffix is empty.";
		return SelectResult::ParseError;
	}

	rapidjson::Document doc;
	doc.Parse(json.data(), json.size());
	if (doc.HasParseError())
	{
		if (error)
			*error = "Releases response is not valid JSON.";
		return SelectResult::ParseError;
	}

	if (!doc.IsArray())
	{
		if (!ExtractErrorMessage(doc, error) && error)
			*error = "Releases JSON is not an array.";
		return SelectResult::ParseError;
	}

	for (const rapidjson::Value& release : doc.GetArray())
	{
		if (!release.IsObject())
			continue;

		if (GetBoolMember(release, "draft", false) || GetBoolMember(release, "prerelease", false))
			continue;

		const std::string_view tag_name = GetStringMember(release, "tag_name");
		if (tag_name.empty())
			continue;

		// Stop as soon as we reach the currently installed release so we never
		// downgrade past a newer release whose asset for this platform is not yet uploaded.
		if (!current_version.empty() && tag_name == current_version)
			return SelectResult::UpToDate;

		const auto assets_it = release.FindMember("assets");
		if (assets_it == release.MemberEnd() || !assets_it->value.IsArray())
			continue;

		for (const rapidjson::Value& asset : assets_it->value.GetArray())
		{
			if (!asset.IsObject())
				continue;

			const std::string_view asset_name = GetStringMember(asset, "name");
			if (asset_name.empty() || !asset_name.ends_with(asset_suffix))
				continue;
			if (asset_name.find("-symbols") != std::string_view::npos)
				continue;

			const std::string_view download_url = GetStringMember(asset, "browser_download_url");
			if (!IsUsableDownloadUrl(download_url))
				continue;

			const auto size_it = asset.FindMember("size");
			if (size_it == asset.MemberEnd() || !size_it->value.IsUint64())
				continue;

			const u64 download_size = size_it->value.GetUint64();
			if (download_size == 0)
				continue;

			if (!last_skipped_version.empty() && tag_name == last_skipped_version)
				return SelectResult::Skipped;

			if (out)
			{
				out->tag_name = std::string(tag_name);
				out->published_at = std::string(GetStringMember(release, "published_at"));
				out->body = std::string(GetStringMember(release, "body"));
				out->asset_name = std::string(asset_name);
				out->download_url = std::string(download_url);
				out->download_size = download_size;
			}
			return SelectResult::UpdateAvailable;
		}
	}

	if (error)
		*error = "No matching release asset found for this platform.";
	return SelectResult::NoMatchingRelease;
}

bool GitHubUpdater::ParseCompareJson(std::string_view json, ChangeList* out, std::string* error)
{
	rapidjson::Document doc;
	doc.Parse(json.data(), json.size());
	if (doc.HasParseError())
	{
		if (error)
			*error = "Change list response is not valid JSON.";
		return false;
	}

	if (!doc.IsObject())
	{
		if (error)
			*error = "Change list JSON is not an object.";
		return false;
	}

	const auto commits_it = doc.FindMember("commits");
	if (commits_it == doc.MemberEnd() || !commits_it->value.IsArray())
	{
		if (!ExtractErrorMessage(doc, error) && error)
			*error = "Change list JSON is missing commits array.";
		return false;
	}

	ChangeList result;
	for (const rapidjson::Value& entry : commits_it->value.GetArray())
	{
		if (!entry.IsObject())
			continue;

		const auto commit_it = entry.FindMember("commit");
		if (commit_it == entry.MemberEnd() || !commit_it->value.IsObject())
			continue;

		const rapidjson::Value& commit_obj = commit_it->value;
		const std::string_view full_message = GetStringMember(commit_obj, "message");
		if (full_message.find("[SAVEVERSION+]") != std::string_view::npos)
			result.breaks_save_states = true;
		if (full_message.find("[SETTINGSVERSION+]") != std::string_view::npos)
			result.increases_settings_version = true;

		std::string_view first_line = full_message;
		const size_t newline_pos = first_line.find_first_of("\r\n");
		if (newline_pos != std::string_view::npos)
			first_line = first_line.substr(0, newline_pos);

		if (first_line.empty())
			continue;

		std::string_view author;
		const auto author_it = commit_obj.FindMember("author");
		if (author_it != commit_obj.MemberEnd() && author_it->value.IsObject())
			author = GetStringMember(author_it->value, "name");

		result.commits.push_back(CommitEntry{std::string(first_line), std::string(author)});
	}

	if (out)
		*out = std::move(result);
	return true;
}
