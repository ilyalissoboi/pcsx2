// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "AutoUpdaterDialog.h"
#include "MainWindow.h"
#include "QtHost.h"
#include "QtProgressCallback.h"
#include "QtUtils.h"

#include "pcsx2/BuildVersion.h"
#include "pcsx2/GitHubUpdater.h"
#include "pcsx2/Host.h"

#include "updater/UpdaterExtractor.h"

#include "common/Assertions.h"
#include "common/CocoaTools.h"
#include "common/Console.h"
#include "common/Error.h"
#include "common/FileSystem.h"
#include "common/HTTPDownloader.h"
#include "common/Path.h"
#include "common/StringUtil.h"

#include <functional>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QProcess>
#include <QtCore/QString>
#include <QtCore/QTemporaryDir>
#include <QtWidgets/QDialog>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QProgressDialog>

#ifdef _WIN32
#include "common/RedtapeWindows.h"
#include <shellapi.h>
#endif

// Interval at which HTTP requests are polled.
static constexpr u32 HTTP_POLL_INTERVAL = 10;

// Default GitHub repository used for release links on unofficial builds.
static constexpr const char* DEFAULT_GITHUB_RELEASES_REPO = "ilyalissoboi/pcsx2";

// Release CI builds generate GitHubUpdaterConfig.h with GITHUB_UPDATER_REPO and
// GITHUB_UPDATER_ASSET_SUFFIX. Local builds omit it so auto-update stays disabled.
#if __has_include("GitHubUpdaterConfig.h")
#include "GitHubUpdaterConfig.h"
#if defined(GITHUB_UPDATER_REPO) && defined(GITHUB_UPDATER_ASSET_SUFFIX)
#define GITHUB_UPDATER_SUPPORTED
#endif
#endif

// Single stable release channel.
static constexpr const char* DEFAULT_UPDATER_CHANNEL = "stable";
static const char* UPDATE_TAGS[] = {DEFAULT_UPDATER_CHANNEL};

AutoUpdaterDialog::AutoUpdaterDialog(QWidget* parent /* = nullptr */)
	: QDialog(parent)
{
	m_ui.setupUi(this);

	setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);

	connect(m_ui.downloadAndInstall, &QPushButton::clicked, this, &AutoUpdaterDialog::downloadUpdateClicked);
	connect(m_ui.skipThisUpdate, &QPushButton::clicked, this, &AutoUpdaterDialog::skipThisUpdateClicked);
	connect(m_ui.remindMeLater, &QPushButton::clicked, this, &AutoUpdaterDialog::remindMeLaterClicked);

	m_http = HTTPDownloader::Create(Host::GetHTTPUserAgent());
	if (!m_http)
		Console.Error("Failed to create HTTP downloader, auto updater will not be available.");
}

AutoUpdaterDialog::~AutoUpdaterDialog() = default;

bool AutoUpdaterDialog::isSupported()
{
#ifdef GITHUB_UPDATER_SUPPORTED
#ifdef __linux__
	// For Linux, we need to check whether we're running from an AppImage.
	if (!std::getenv("APPIMAGE"))
	{
		Console.Warning("Release build is not running from an AppImage. Disabling automatic updater.");
		return false;
	}

	return true;
#elif defined(_WIN32) || defined(__APPLE__)
	// Windows, macOS - always supported when built with GitHubUpdaterConfig.h.
	return true;
#else
	return false;
#endif
#else
	return false;
#endif
}

QStringList AutoUpdaterDialog::getTagList()
{
	if (!isSupported())
		return QStringList();

	return QStringList(std::begin(UPDATE_TAGS), std::end(UPDATE_TAGS));
}

std::string AutoUpdaterDialog::getDefaultTag()
{
	if (!isSupported())
		return {};

	return DEFAULT_UPDATER_CHANNEL;
}

QString AutoUpdaterDialog::getReleasesPageUrl()
{
#ifdef GITHUB_UPDATER_REPO
	return QString::fromStdString(GitHubUpdater::BuildReleasesPageUrl(GITHUB_UPDATER_REPO));
#else
	return QString::fromStdString(GitHubUpdater::BuildReleasesPageUrl(DEFAULT_GITHUB_RELEASES_REPO));
#endif
}

QString AutoUpdaterDialog::getCurrentVersion()
{
	if (BuildVersion::GitTag && BuildVersion::GitTag[0] != '\0')
		return QString::fromUtf8(BuildVersion::GitTag);
	return QString::fromUtf8(BuildVersion::GitRev);
}

QString AutoUpdaterDialog::getCurrentVersionDate()
{
	return QString::fromUtf8(BuildVersion::GitDate);
}

QString AutoUpdaterDialog::getCurrentVersionLocalDate()
{
	const QString raw_date(getCurrentVersionDate());
	if (raw_date.isEmpty())
		return {};

	const QDateTime t = QDateTime::fromString(raw_date + " +0000", QStringLiteral("ddd MMM d HH:mm:ss yyyy tt"));
	return t.isValid() ? QLocale::system().toString(t.toLocalTime(), QLocale::LongFormat) : raw_date;
}

void AutoUpdaterDialog::reportError(const char* msg, ...)
{
	std::va_list ap;
	va_start(ap, msg);
	std::string full_msg = StringUtil::StdStringFromFormatV(msg, ap);
	va_end(ap);

	// don't display errors when we're doing an automatic background check, it's just annoying
	Console.Error("Updater Error: %s", full_msg.c_str());
	if (m_display_messages)
		QMessageBox::critical(this, tr("Updater Error"), QString::fromStdString(full_msg));
}

bool AutoUpdaterDialog::ensureHttpReady()
{
	if (!m_http)
		return false;

	if (!m_http_poll_timer)
	{
		m_http_poll_timer = new QTimer(this);
		m_http_poll_timer->connect(m_http_poll_timer, &QTimer::timeout, this, &AutoUpdaterDialog::httpPollTimerPoll);
	}

	if (!m_http_poll_timer->isActive())
	{
		m_http_poll_timer->setSingleShot(false);
		m_http_poll_timer->setInterval(HTTP_POLL_INTERVAL);
		m_http_poll_timer->start();
	}

	return true;
}

void AutoUpdaterDialog::httpPollTimerPoll()
{
	pxAssert(m_http);
	m_http->PollRequests();

	if (!m_http->HasAnyRequests())
	{
		Console.WriteLn("(AutoUpdaterDialog) All HTTP requests done.");
		m_http_poll_timer->stop();
	}
}

void AutoUpdaterDialog::queueUpdateCheck(bool display_message)
{
	m_display_messages = display_message;

#ifdef GITHUB_UPDATER_SUPPORTED
	if (isSupported())
	{
		if (!ensureHttpReady())
		{
			emit updateCheckCompleted();
			return;
		}

		m_http->CreateRequest(GitHubUpdater::BuildReleasesUrl(GITHUB_UPDATER_REPO),
			std::bind(&AutoUpdaterDialog::getLatestReleaseComplete, this, std::placeholders::_1, std::placeholders::_3));
		return;
	}
#endif

	emit updateCheckCompleted();
}

void AutoUpdaterDialog::getLatestReleaseComplete(s32 status_code, std::vector<u8> data)
{
#ifdef GITHUB_UPDATER_SUPPORTED
	if (!isSupported())
		return;

	if (status_code == HTTPDownloader::HTTP_STATUS_OK)
	{
		const std::string current_version(getCurrentVersion().toStdString());
		const std::string last_skipped_version(Host::GetBaseStringSettingValue("AutoUpdater", "LastVersion"));
		const std::string_view json(reinterpret_cast<const char*>(data.data()), data.size());

		GitHubUpdater::ReleaseInfo release;
		std::string error;
		const GitHubUpdater::SelectResult result = GitHubUpdater::SelectLatestRelease(
			json, GITHUB_UPDATER_ASSET_SUFFIX, current_version, last_skipped_version, &release, &error);

		Console.WriteLn(Color_StrongGreen, "Current version: %s", current_version.c_str());
		Console.WriteLn(Color_StrongOrange, "Last skipped version: %s", last_skipped_version.c_str());

		switch (result)
		{
			case GitHubUpdater::SelectResult::UpdateAvailable:
				Console.WriteLn(Color_StrongYellow, "Latest version: %s (%s)", release.tag_name.c_str(), release.asset_name.c_str());
				Console.WriteLn(Color_StrongRed, "Update needed.");
				m_latest_version = QString::fromStdString(release.tag_name);
				m_latest_version_timestamp = QDateTime::fromString(QString::fromStdString(release.published_at), Qt::ISODate);
				m_latest_release_notes = QString::fromStdString(release.body);
				m_download_url = QString::fromStdString(release.download_url);
				m_download_size = release.download_size;
				showUpdateDialog();
				break;

			case GitHubUpdater::SelectResult::UpToDate:
			case GitHubUpdater::SelectResult::Skipped:
				Console.WriteLn(Color_StrongGreen, "No update needed.");
				if (m_display_messages)
				{
					QMessageBox::information(this, tr("Automatic Updater"),
						tr("No updates are currently available. Please try again later."));
				}
				break;

			case GitHubUpdater::SelectResult::NoMatchingRelease:
			case GitHubUpdater::SelectResult::ParseError:
				reportError("%s", error.c_str());
				break;
		}
	}
	else if (status_code == 403 || status_code == 429)
	{
		reportError("GitHub API rate limit exceeded (HTTP %d). Please try again later.", status_code);
	}
	else
	{
		reportError("Failed to download latest release info: HTTP %d", status_code);
	}
#else
	(void)status_code;
	(void)data;
#endif

	emit updateCheckCompleted();
}

void AutoUpdaterDialog::queueGetChanges()
{
#ifdef GITHUB_UPDATER_SUPPORTED
	if (!isSupported())
	{
		m_ui.downloadAndInstall->setEnabled(true);
		return;
	}

	if (!BuildVersion::GitHash || BuildVersion::GitHash[0] == '\0' || !ensureHttpReady())
	{
		showFallbackReleaseNotes();
		m_ui.downloadAndInstall->setEnabled(true);
		return;
	}

	m_http->CreateRequest(
		GitHubUpdater::BuildCompareUrl(GITHUB_UPDATER_REPO, BuildVersion::GitHash, m_latest_version.toStdString()),
		std::bind(&AutoUpdaterDialog::getChangesComplete, this, std::placeholders::_1, std::placeholders::_3));
#else
	m_ui.downloadAndInstall->setEnabled(true);
#endif
}

void AutoUpdaterDialog::showFallbackReleaseNotes()
{
	if (!m_latest_release_notes.isEmpty())
	{
		const QString html = tr("<h2>Release Notes:</h2><p>%1</p>")
								 .arg(m_latest_release_notes.toHtmlEscaped().replace(QStringLiteral("\n"), QStringLiteral("<br>")));
		m_ui.updateNotes->setText(html);
	}
	else
	{
		m_ui.updateNotes->setText(tr("No change list available."));
	}
}

void AutoUpdaterDialog::getChangesComplete(s32 status_code, std::vector<u8> data)
{
	if (!isSupported())
	{
		m_ui.downloadAndInstall->setEnabled(true);
		return;
	}

	if (status_code == HTTPDownloader::HTTP_STATUS_OK)
	{
		const std::string_view json(reinterpret_cast<const char*>(data.data()), data.size());
		GitHubUpdater::ChangeList change_list;
		std::string error;
		if (GitHubUpdater::ParseCompareJson(json, &change_list, &error) && !change_list.commits.empty())
		{
			QString changes_html = tr("<h2>Changes:</h2>");
			changes_html += QStringLiteral("<ul>");

			for (const GitHubUpdater::CommitEntry& commit : change_list.commits)
			{
				const QString message = QString::fromStdString(commit.message).toHtmlEscaped();
				const QString author = QString::fromStdString(commit.author).toHtmlEscaped();
				changes_html += QStringLiteral("<li>%1 <i>(%2)</i></li>").arg(message).arg(author);
			}

			changes_html += QStringLiteral("</ul>");

			if (change_list.breaks_save_states)
			{
				changes_html.prepend(tr("<h2>Save State Warning</h2><p>Installing this update will make your save states "
										"<b>incompatible</b>. Please ensure you have saved your games to a Memory Card "
										"before installing this update or you will lose progress.</p>"));

				m_update_will_break_save_states = true;
			}

			if (change_list.increases_settings_version)
			{
				changes_html.prepend(
					tr("<h2>Settings Warning</h2><p>Installing this update will reset your program configuration. Please note "
					   "that you will have to reconfigure your settings after this update.</p>"));
			}
			m_ui.updateNotes->setText(changes_html);
		}
		else if (!m_latest_release_notes.isEmpty())
		{
			showFallbackReleaseNotes();
		}
		else
		{
			reportError("%s", error.empty() ? "No commits found in change list" : error.c_str());
			showFallbackReleaseNotes();
		}
	}
	else if (!m_latest_release_notes.isEmpty())
	{
		Console.Warning("Failed to download change list (HTTP %d); falling back to release notes.", status_code);
		showFallbackReleaseNotes();
	}
	else
	{
		reportError("Failed to download change list: HTTP %d", status_code);
		showFallbackReleaseNotes();
	}

	m_ui.downloadAndInstall->setEnabled(true);
}

void AutoUpdaterDialog::downloadUpdateClicked()
{
	if (m_update_will_break_save_states)
	{
		QMessageBox msgbox;
		msgbox.setIcon(QMessageBox::Critical);
		msgbox.setWindowModality(Qt::ApplicationModal);
		msgbox.setWindowIcon(QtHost::GetAppIcon());
		msgbox.setWindowTitle(tr("Savestate Warning"));
		msgbox.setText(tr("<h1>WARNING</h1><p style='font-size:12pt;'>Installing this update will make your <b>save states incompatible</b>, <i>be sure to save any progress to your memory cards before proceeding</i>.</p><p>Do you wish to continue?</p>"));
		msgbox.addButton(QMessageBox::Yes);
		msgbox.addButton(QMessageBox::No);
		msgbox.setDefaultButton(QMessageBox::No);
		// This makes the box wider, for some reason sizing boxes in Qt is hard - Source: The internet.
		QSpacerItem* horizontalSpacer = new QSpacerItem(500, 0, QSizePolicy::Minimum, QSizePolicy::Expanding);
		QGridLayout* layout = (QGridLayout*)msgbox.layout();
		layout->addItem(horizontalSpacer, layout->rowCount(), 0, 1, layout->columnCount());
		if (msgbox.exec() != QMessageBox::Yes)
			return;
	}

	m_display_messages = true;

	std::optional<bool> download_result;
	QtModalProgressCallback progress(this);
	progress.SetTitle(tr("Automatic Updater").toUtf8().constData());
	progress.SetStatusText(tr("Downloading %1...").arg(m_latest_version).toUtf8().constData());
	progress.GetDialog().setWindowIcon(windowIcon());
	progress.SetCancellable(true);

	m_http->CreateRequest(
		m_download_url.toStdString(),
		[this, &download_result, &progress](s32 status_code, const std::string&, std::vector<u8> data) {
			if (status_code == HTTPDownloader::HTTP_STATUS_CANCELLED)
				return;

			if (status_code != HTTPDownloader::HTTP_STATUS_OK)
			{
				reportError("Download failed: %d", status_code);
				download_result = false;
				return;
			}

			if (data.empty())
			{
				reportError("Download failed: Update is empty");
				download_result = false;
				return;
			}

			download_result = processUpdate(data, progress.GetDialog());
		},
		&progress);


	// Since we're going to block, don't allow the timer to poll, otherwise the progress callback can cause the timer to
	// run, and recursively poll again.
	if (m_http_poll_timer)
		m_http_poll_timer->stop();

	// Block until completion.
	while (m_http->HasAnyRequests())
	{
		QApplication::processEvents(QEventLoop::AllEvents, HTTP_POLL_INTERVAL);
		m_http->PollRequests();
	}

	if (download_result.value_or(false))
	{
		// updater started. since we're a modal on the main window, we have to queue this.
		QMetaObject::invokeMethod(g_main_window, "requestExit", Qt::QueuedConnection, Q_ARG(bool, true));
		done(0);
	}

	// download error or cancelled
}

void AutoUpdaterDialog::showUpdateDialog()
{
	// Don't show the dialog if a game started while the update info was downloading. Some people have
	// really slow connections, apparently. If we're a manual triggered update check, then display
	// regardless. This will fall through and signal main to delete us.
	if (!m_display_messages &&
		(QtHost::IsVMValid() || (g_emu_thread->isRunningFullscreenUI() && g_emu_thread->isFullscreen())))
	{
		Console.WriteLn(Color_StrongRed, "Not showing update dialog due to active VM.");
		return;
	}

	const QString current_version(getCurrentVersion());
	const QString current_date(getCurrentVersionLocalDate());
	if (!current_date.isEmpty())
		m_ui.currentVersion->setText(tr("Current Version: %1 (%2)").arg(current_version).arg(current_date));
	else
		m_ui.currentVersion->setText(tr("Current Version: %1").arg(current_version));

	if (m_latest_version_timestamp.isValid())
	{
		m_ui.newVersion->setText(tr("New Version: %1 (%2)")
									 .arg(m_latest_version)
									 .arg(QLocale::system().toString(m_latest_version_timestamp.toLocalTime(), QLocale::LongFormat)));
	}
	else
	{
		m_ui.newVersion->setText(tr("New Version: %1").arg(m_latest_version));
	}

	m_ui.downloadSize->setText(tr("Download Size: %1 MB").arg(static_cast<double>(m_download_size) / 1048576.0, 0, 'f', 2));
	m_ui.updateNotes->setText(tr("Loading..."));
	queueGetChanges();

	// We have to defer this, because it comes back through the timer/HTTP callback...
	QMetaObject::invokeMethod(this, "exec", Qt::QueuedConnection);
}

void AutoUpdaterDialog::skipThisUpdateClicked()
{
	Host::SetBaseStringSettingValue("AutoUpdater", "LastVersion", m_latest_version.toUtf8().constData());
	Host::CommitBaseSettingChanges();
	done(0);
}

void AutoUpdaterDialog::remindMeLaterClicked()
{
	done(0);
}

#if defined(_WIN32)

bool AutoUpdaterDialog::doesUpdaterNeedElevation(const std::string& application_dir) const
{
	// Try to create a dummy text file in the PCSX2 updater directory. If it fails, we probably won't have write permission.
	const std::string dummy_path = Path::Combine(application_dir, "update.txt");
	auto fp = FileSystem::OpenManagedCFile(dummy_path.c_str(), "wb");
	if (!fp)
		return true;

	fp.reset();
	FileSystem::DeleteFilePath(dummy_path.c_str());
	return false;
}

bool AutoUpdaterDialog::processUpdate(const std::vector<u8>& data, QProgressDialog&)
{
	const std::string& application_dir = EmuFolders::AppRoot;
	const std::string update_zip_path = Path::Combine(EmuFolders::DataRoot, UPDATER_ARCHIVE_NAME);
	const std::string updater_path = Path::Combine(EmuFolders::DataRoot, UPDATER_EXECUTABLE);

	if ((FileSystem::FileExists(update_zip_path.c_str()) && !FileSystem::DeleteFilePath(update_zip_path.c_str())))
	{
		reportError("Removing existing update zip failed");
		return false;
	}

	if (!FileSystem::WriteBinaryFile(update_zip_path.c_str(), data.data(), data.size()))
	{
		reportError("Writing update zip to '%s' failed", update_zip_path.c_str());
		return false;
	}

	std::string updater_extract_error;
	if (!ExtractUpdater(update_zip_path.c_str(), updater_path.c_str(), &updater_extract_error))
	{
		reportError("Extracting updater failed: %s", updater_extract_error.c_str());
		return false;
	}

	return doUpdate(application_dir, update_zip_path, updater_path);
}

bool AutoUpdaterDialog::doUpdate(const std::string& application_dir, const std::string& zip_path, const std::string& updater_path)
{
	const std::string program_path = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdString();
	if (program_path.empty())
	{
		reportError("Failed to get current application path");
		return false;
	}

	const std::wstring wupdater_path = StringUtil::UTF8StringToWideString(updater_path);
	const std::wstring wapplication_dir = StringUtil::UTF8StringToWideString(application_dir);
	const std::wstring arguments = StringUtil::UTF8StringToWideString(fmt::format("{} \"{}\" \"{}\" \"{}\"",
		QCoreApplication::applicationPid(), application_dir, zip_path, program_path));

	const bool needs_elevation = doesUpdaterNeedElevation(application_dir);

	SHELLEXECUTEINFOW sei = {};
	sei.cbSize = sizeof(sei);
	sei.lpVerb = needs_elevation ? L"runas" : nullptr; // needed to trigger elevation
	sei.lpFile = wupdater_path.c_str();
	sei.lpParameters = arguments.c_str();
	sei.lpDirectory = wapplication_dir.c_str();
	sei.nShow = SW_SHOWNORMAL;
	if (!ShellExecuteExW(&sei))
	{
		reportError("Failed to start %s: %s", needs_elevation ? "elevated updater" : "updater",
			Error::CreateWin32(GetLastError()).GetDescription().c_str());
		return false;
	}

	return true;
}

void AutoUpdaterDialog::cleanupAfterUpdate()
{
	// If we weren't portable, then updater executable gets left in the application directory.
	if (EmuFolders::AppRoot == EmuFolders::DataRoot)
		return;

	const std::string updater_path = Path::Combine(EmuFolders::DataRoot, UPDATER_EXECUTABLE);
	if (!FileSystem::FileExists(updater_path.c_str()))
		return;

	if (!FileSystem::DeleteFilePath(updater_path.c_str()))
	{
		QMessageBox::critical(nullptr, tr("Updater Error"), tr("Failed to remove updater exe after update."));
		return;
	}
}

#elif defined(__linux__)

bool AutoUpdaterDialog::processUpdate(const std::vector<u8>& data, QProgressDialog&)
{
	const char* appimage_path = std::getenv("APPIMAGE");
	if (!appimage_path || !FileSystem::FileExists(appimage_path))
	{
		reportError("Missing APPIMAGE.");
		return false;
	}

	const QString qappimage_path(QString::fromUtf8(appimage_path));
	if (!QFile::exists(qappimage_path))
	{
		reportError("Current AppImage does not exist: %s", appimage_path);
		return false;
	}

	const QString new_appimage_path(qappimage_path + QStringLiteral(".new"));
	const QString backup_appimage_path(qappimage_path + QStringLiteral(".backup"));
	Console.WriteLn("APPIMAGE = %s", appimage_path);
	Console.WriteLn("Backup AppImage path = %s", backup_appimage_path.toUtf8().constData());
	Console.WriteLn("New AppImage path = %s", new_appimage_path.toUtf8().constData());

	// Remove old "new" appimage and existing backup appimage.
	if (QFile::exists(new_appimage_path) && !QFile::remove(new_appimage_path))
	{
		reportError("Failed to remove old destination AppImage: %s", new_appimage_path.toUtf8().constData());
		return false;
	}
	if (QFile::exists(backup_appimage_path) && !QFile::remove(backup_appimage_path))
	{
		reportError("Failed to remove old backup AppImage: %s", new_appimage_path.toUtf8().constData());
		return false;
	}

	// Write "new" appimage.
	{
		// We want to copy the permissions from the old appimage to the new one.
		QFile old_file(qappimage_path);
		const QFileDevice::Permissions old_permissions = old_file.permissions();
		QFile new_file(new_appimage_path);
		if (!new_file.open(QIODevice::WriteOnly) ||
			new_file.write(reinterpret_cast<const char*>(data.data()), static_cast<qint64>(data.size())) != static_cast<qint64>(data.size()) ||
			!new_file.setPermissions(old_permissions))
		{
			QFile::remove(new_appimage_path);
			reportError("Failed to write new destination AppImage: %s", new_appimage_path.toUtf8().constData());
			return false;
		}
	}

	// Rename "old" appimage.
	if (!QFile::rename(qappimage_path, backup_appimage_path))
	{
		reportError("Failed to rename old AppImage to %s", backup_appimage_path.toUtf8().constData());
		QFile::remove(new_appimage_path);
		return false;
	}

	// Rename "new" appimage.
	if (!QFile::rename(new_appimage_path, qappimage_path))
	{
		reportError("Failed to rename new AppImage to %s", qappimage_path.toUtf8().constData());
		return false;
	}

	// Execute new appimage.
	QStringList arguments{QStringLiteral("-updatecleanup")};
	if (EmuConfig.IsPortableMode)
		arguments << QStringLiteral("-portable");

	QProcess* new_process = new QProcess();
	new_process->setProgram(qappimage_path);
	new_process->setArguments(arguments);
	if (!new_process->startDetached())
	{
		reportError("Failed to execute new AppImage.");
		return false;
	}

	// We exit once we return.
	return true;
}

void AutoUpdaterDialog::cleanupAfterUpdate()
{
	// Remove old/backup AppImage.
	const char* appimage_path = std::getenv("APPIMAGE");
	if (!appimage_path)
		return;

	const QString qappimage_path(QString::fromUtf8(appimage_path));
	const QString backup_appimage_path(qappimage_path + QStringLiteral(".backup"));
	if (!QFile::exists(backup_appimage_path))
		return;

	Console.WriteLn(Color_StrongOrange, QStringLiteral("Removing backup AppImage %1").arg(backup_appimage_path).toStdString());
	if (!QFile::remove(backup_appimage_path))
		Console.Error(QStringLiteral("Failed to remove backup AppImage %1").arg(backup_appimage_path).toStdString());
}

#elif defined(__APPLE__)

static QString UpdateVersionNumberInName(QString name, QStringView new_version)
{
	QString current_version_string(AutoUpdaterDialog::getCurrentVersion());
	QStringView current_version = current_version_string;
	if (!current_version.empty() && !new_version.empty() && current_version[0] == 'v' && new_version[0] == 'v')
	{
		current_version = current_version.mid(1);
		new_version = new_version.mid(1);
	}
	if (!current_version.empty() && !new_version.empty())
		name.replace(current_version.data(), current_version.size(), new_version.data(), new_version.size());
	return name;
}

// Needs proper testing on Apple Silicon with ad-hoc signed fork .tar.xz bundles.
bool AutoUpdaterDialog::processUpdate(const std::vector<u8>& data, QProgressDialog& progress)
{
	std::optional<std::string> path = CocoaTools::GetNonTranslocatedBundlePath();
	if (!path.has_value())
	{
		reportError("Couldn't get bundle path");
		return false;
	}

	QFileInfo info(QString::fromStdString(*path));
	if (!info.isBundle())
	{
		reportError("Application %s isn't a bundle", path->c_str());
		return false;
	}
	if (info.suffix() != QStringLiteral("app"))
	{
		reportError("Unexpected application suffix %s on %s", info.suffix().toUtf8().constData(), path->c_str());
		return false;
	}
	QString open_path;
	{
		QTemporaryDir temp_dir(info.path() + QStringLiteral("/PCSX2-UpdateStaging-XXXXXX"));
		if (!temp_dir.isValid())
		{
			reportError("Failed to create update staging directory");
			return false;
		}

		constexpr size_t chunk_size = 65536;
		progress.setLabelText(QStringLiteral("Unpacking update..."));
		progress.reset();
		progress.setRange(0, static_cast<int>((data.size() + chunk_size - 1) / chunk_size));

		QProcess untar;
		untar.setProgram(QStringLiteral("/usr/bin/tar"));
		untar.setArguments({QStringLiteral("xC"), temp_dir.path()});
		untar.start();
		for (size_t i = 0; i < data.size(); i += chunk_size)
		{
			progress.setValue(static_cast<int>(i / chunk_size));
			const size_t amt = std::min(data.size() - i, chunk_size);
			if (progress.wasCanceled() ||
				untar.write(reinterpret_cast<const char*>(data.data() + i), static_cast<qsizetype>(amt)) != static_cast<qsizetype>(amt))
			{
				if (!progress.wasCanceled())
					reportError("Failed to unpack update (write stopped short)");
				untar.closeWriteChannel();
				if (!untar.waitForFinished(1000))
					untar.kill();
				return false;
			}
		}
		untar.closeWriteChannel();
		while (!untar.waitForFinished(1000))
		{
			if (progress.wasCanceled())
			{
				untar.kill();
				return false;
			}
		}
		progress.setValue(progress.maximum());
		if (untar.exitCode() != EXIT_SUCCESS)
		{
			QByteArray msg = untar.readAllStandardError();
			const char* join = msg.isEmpty() ? "" : ": ";
			reportError("Failed to unpack update (tar exited with %u%s%s)", untar.exitCode(), join, msg.toStdString().c_str());
			return false;
		}

		QFileInfoList temp_dir_contents = QDir(temp_dir.path()).entryInfoList(QDir::Filter::Dirs | QDir::Filter::NoDotAndDotDot);
		auto new_app = std::find_if(temp_dir_contents.begin(), temp_dir_contents.end(), [](const QFileInfo& file) { return file.suffix() == QStringLiteral("app"); });
		if (new_app == temp_dir_contents.end())
		{
			reportError("Couldn't find application in update package");
			return false;
		}
		QString new_name = UpdateVersionNumberInName(info.completeBaseName(), m_latest_version);
		std::optional<std::string> trashed_path = CocoaTools::MoveToTrash(*path);
		if (!trashed_path.has_value())
		{
			reportError("Failed to trash old application");
			return false;
		}
		open_path = info.path() + QStringLiteral("/") + new_name + QStringLiteral(".app");
		if (!QFile::rename(new_app->absoluteFilePath(), open_path))
		{
			QFile::rename(QString::fromStdString(*trashed_path), info.filePath());
			reportError("Failed to move new application into place (couldn't rename '%s' to '%s')",
				new_app->absoluteFilePath().toUtf8().constData(), open_path.toUtf8().constData());
			return false;
		}
		QDir(QString::fromStdString(*trashed_path)).removeRecursively();
	}
	// For some reason if I use QProcess the shell gets killed immediately with SIGKILL, but NSTask is fine...
	if (!CocoaTools::DelayedLaunch(open_path.toStdString()))
	{
		reportError("Failed to start new application");
		return false;
	}
	return true;
}

void AutoUpdaterDialog::cleanupAfterUpdate()
{
}

#else

bool AutoUpdaterDialog::processUpdate(const std::vector<u8>& data, QProgressDialog& progress)
{
	return false;
}

void AutoUpdaterDialog::cleanupAfterUpdate()
{
}

#endif

#include "moc_AutoUpdaterDialog.cpp"
