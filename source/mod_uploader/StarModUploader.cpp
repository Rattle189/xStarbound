#include <QApplication>
#include <QBuffer>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QProgressDialog>
#include <QMessageBox>

#include "StarModUploader.hpp"
#include "StarFile.hpp"
#include "StarThread.hpp"
#include "StarLexicalCast.hpp"
#include "StarPackedAssetSource.hpp"
#include "StarStringConversion.hpp"

namespace Star {

const char* const ModUploaderHelp = R"HELP(
xStarbound Steam Workshop Mod Uploader
--------------------------------------
Usage:
  mod_uploader [options]

Options:
  -g, --include-git-files      Includes Git files, i.e., the .git directory, the .github directory,
                               .gitignore, .gitkeep, .gitmodules, .gitattributes and .gitlab-ci.yml,
                               in any uploaded mod source. Without this option, Git files will be
                               stripped.

  --help                       Displays this help message.

Examples:
  mod_uploader --include-git-files
    Uploads the mod source with all Git-related files included.

  mod_uploader --help
    Displays this help message.
)HELP";

// Steam requires preview images to be under 1 MB; see `ISteamUGC::SetItemPreview`.
constexpr qint64 MaxPreviewSize = 1024 * 1024;
constexpr int MaxShownPreviewSize = 160;

const char* const PreviewTooLargeMessage = "The preview image must be smaller than 1 MB, or Steam will reject it";

const char* const DefaultPakName = "contents.pak";

// Returns the name to give the uploaded `.pak` file, or nothing if the entered name can't be used.
static Maybe<String> pakFileName(QString name) {
  name = name.trimmed();
  if (name.endsWith(".pak", Qt::CaseInsensitive))
    name.chop(4);
  else if (name.isEmpty())
    return String(DefaultPakName);

  // The game skips any files starting with `.` or `_`.
  if (name.isEmpty() || name.startsWith('.') || name.startsWith('_') || name.toUtf8().size() > 200)
    return {};

  // The file must also be valid on every OS that subscribers may be using.
  for (QChar c : name) {
    if (c.unicode() < 0x20 || QString("<>:\"/\\|?*").contains(c))
      return {};
  }

  // The game only recognises a lowercase `.pak` extension.
  return toSString(name + ".pak");
}

// Checks the file signature instead of asking Qt, because the image formats supported by Qt depend on how it was built.
static bool isSteamPreviewFormat(QByteArray const& data) {
  return data.startsWith("\x89PNG\r\n\x1a\n") || data.startsWith("\xff\xd8\xff") || data.startsWith("GIF87a")
      || data.startsWith("GIF89a");
}

Maybe<ModUploader::ParsedArgs> ModUploader::parseArguments(int argc, char* argv[]) {
  Deque<String> args = Deque<String>(argv + 1, argv + argc);
  ParsedArgs parsedArguments;

  while (!args.empty()) {
    String const& arg = args.takeFirst();
    if (arg == "--help") {
      parsedArguments.shownHelp = true;
      coutf(ModUploaderHelp);
    } else if (arg == "-g" || arg == "--include-git-files") {
      parsedArguments.addGitFiles = true;
    }
  }

  return parsedArguments;
}

ModUploader::ModUploader(ParsedArgs parsedArguments)
  : QMainWindow(), m_ignoreGitFiles(!parsedArguments.addGitFiles) {

  auto selectDirectoryButton = new QPushButton("Select Mod Directory");
  m_directoryLabel = new QLabel();
  m_reloadButton = new QPushButton("Reload");
  m_nameEditor = new QLineEdit();
  m_titleEditor = new QLineEdit();
  m_authorEditor = new QLineEdit();
  m_versionEditor = new QLineEdit();
  m_fileNameEditor = new QLineEdit();
  m_fileNameEditor->setPlaceholderText(DefaultPakName);
  m_descriptionEditor = new SPlainTextEdit();
  m_previewImageLabel = new QLabel();
  auto selectPreviewImageButton = new QPushButton("Select");
  m_modIdLabel = new QLabel();
  auto resetModIdButton = new QPushButton("Reset Steam Mod Information");
  auto userAgreementLabel = new QLabel("By submitting this item, you agree to the <a href=\"http://steamcommunity.com/sharedfiles/workshoplegalagreement\">workshop terms of service</a>");
  auto uploadButton = new QPushButton("Upload to Steam!");

  m_categorySelectors.set("Armor and Clothes", new QCheckBox("Armor and Clothes"));
  m_categorySelectors.set("Character Improvements", new QCheckBox("Character Improvements"));
  m_categorySelectors.set("Cheats and God Items", new QCheckBox("Cheats and God Items"));
  m_categorySelectors.set("Crafting and Building", new QCheckBox("Crafting and Building"));
  m_categorySelectors.set("Dungeons", new QCheckBox("Dungeons"));
  m_categorySelectors.set("Food and Farming", new QCheckBox("Food and Farming"));
  m_categorySelectors.set("Furniture and Objects", new QCheckBox("Furniture and Objects"));
  m_categorySelectors.set("In-Game Tools", new QCheckBox("In-Game Tools"));
  m_categorySelectors.set("Mechanics", new QCheckBox("Mechanics"));
  m_categorySelectors.set("Miscellaneous", new QCheckBox("Miscellaneous"));
  m_categorySelectors.set("Musical Instruments and Songs", new QCheckBox("Musical Instruments and Songs"));
  m_categorySelectors.set("NPCs and Creatures", new QCheckBox("NPCs and Creatures"));
  m_categorySelectors.set("Planets and Environments", new QCheckBox("Planets and Environments"));
  m_categorySelectors.set("Quests", new QCheckBox("Quests"));
  m_categorySelectors.set("Species", new QCheckBox("Species"));
  m_categorySelectors.set("Ships", new QCheckBox("Ships"));
  m_categorySelectors.set("User Interface", new QCheckBox("User Interface"));
  m_categorySelectors.set("Vehicles and Mounts", new QCheckBox("Vehicles and Mounts"));
  m_categorySelectors.set("Weapons", new QCheckBox("Weapons"));

  m_modIdLabel->setOpenExternalLinks(true);
  userAgreementLabel->setOpenExternalLinks(true);

  connect(selectDirectoryButton, SIGNAL(clicked()), this, SLOT(selectDirectory()));
  connect(m_reloadButton, SIGNAL(clicked()), this, SLOT(loadDirectory()));
  connect(selectPreviewImageButton, SIGNAL(clicked()), this, SLOT(selectPreview()));
  connect(m_nameEditor, SIGNAL(editingFinished()), this, SLOT(writeMetadata()));
  connect(m_titleEditor, SIGNAL(editingFinished()), this, SLOT(writeMetadata()));
  connect(m_authorEditor, SIGNAL(editingFinished()), this, SLOT(writeMetadata()));
  connect(m_versionEditor, SIGNAL(editingFinished()), this, SLOT(writeMetadata()));
  connect(m_fileNameEditor, SIGNAL(editingFinished()), this, SLOT(writeMetadata()));
  connect(m_descriptionEditor, SIGNAL(editingFinished()), this, SLOT(writeMetadata()));
  connect(resetModIdButton, SIGNAL(clicked()), this, SLOT(resetModId()));
  connect(uploadButton, SIGNAL(clicked()), this, SLOT(uploadToSteam()));

  for (auto pair : m_categorySelectors) {
    connect(pair.second, SIGNAL(clicked()), this, SLOT(writeMetadata()));
  }

  auto loadDirectoryLayout = new QHBoxLayout();
  loadDirectoryLayout->addWidget(selectDirectoryButton);
  loadDirectoryLayout->addWidget(m_directoryLabel, 1);
  loadDirectoryLayout->addWidget(m_reloadButton);

  QGridLayout* editorLeftLayout = new QGridLayout();
  editorLeftLayout->addWidget(new QLabel("Name"), 0, 0);
  editorLeftLayout->addWidget(m_nameEditor, 0, 1, 1, 2);

  editorLeftLayout->addWidget(new QLabel("Title"), 1, 0);
  editorLeftLayout->addWidget(m_titleEditor, 1, 1, 1, 2);

  editorLeftLayout->addWidget(new QLabel("Author"), 2, 0);
  editorLeftLayout->addWidget(m_authorEditor, 2, 1, 1, 2);

  editorLeftLayout->addWidget(new QLabel("Version"), 3, 0);
  editorLeftLayout->addWidget(m_versionEditor, 3, 1, 1, 2);

  editorLeftLayout->addWidget(new QLabel("File Name"), 4, 0);
  editorLeftLayout->addWidget(m_fileNameEditor, 4, 1, 1, 2);

  editorLeftLayout->addWidget(new QLabel("Description"), 5, 0);
  editorLeftLayout->addWidget(m_descriptionEditor, 5, 1, 1, 2);

  editorLeftLayout->addWidget(new QLabel("Preview Image"), 6, 0);
  editorLeftLayout->addWidget(m_previewImageLabel, 6, 1);
  editorLeftLayout->addWidget(selectPreviewImageButton, 6, 2);

  editorLeftLayout->addWidget(new QLabel("Mod ID"), 7, 0);
  editorLeftLayout->addWidget(m_modIdLabel, 7, 1);
  editorLeftLayout->addWidget(resetModIdButton, 7, 2);

  editorLeftLayout->addWidget(userAgreementLabel, 8, 0, 1, 3, Qt::AlignCenter);
  editorLeftLayout->addWidget(uploadButton, 9, 0, 1, 3);

  editorLeftLayout->setColumnStretch(1, 1);

  QVBoxLayout* categoryLayout = new QVBoxLayout();
  categoryLayout->addWidget(new QLabel("Categories"));
  auto categoryKeys = m_categorySelectors.keys();
  categoryKeys.sort();
  for (auto k : categoryKeys) {
    categoryLayout->addWidget(m_categorySelectors[k]);
  }
  categoryLayout-> addWidget(new QWidget(), 1);

  QHBoxLayout* editorLayout = new QHBoxLayout();
  editorLayout->addLayout(editorLeftLayout, 1);
  editorLayout->addLayout(categoryLayout);

  m_editorSection = new QWidget();
  m_editorSection->setLayout(editorLayout);

  auto mainLayout = new QVBoxLayout();
  mainLayout->addLayout(loadDirectoryLayout);
  mainLayout->addWidget(m_editorSection);

  auto* centralWidget = new QWidget(this);
  centralWidget->setLayout(mainLayout);
  setCentralWidget(centralWidget);

  m_reloadButton->setEnabled(false);
  m_editorSection->setEnabled(false);

  setWindowTitle("xStarbound Steam Mod Uploader");
  resize(1000, 600);
}

ModUploader::ModUploader() : ModUploader(ParsedArgs{}) {}

void ModUploader::selectDirectory() {
  QString dir = QFileDialog::getExistingDirectory(this, "Select the top-level mod directory");
  m_modDirectory = toSString(dir);

  loadDirectory();
}

void ModUploader::loadDirectory() {
  QProgressDialog progress("Loading mod directory...", "", 0, 0, this);
  progress.setWindowModality(Qt::WindowModal);
  progress.setCancelButton(nullptr);
  progress.setAutoReset(false);
  progress.show();

  if (m_modDirectory && !File::isDirectory(*m_modDirectory))
    m_modDirectory.reset();

  if (!m_modDirectory) {
    m_reloadButton->setEnabled(false);
    m_directoryLabel->setText("");
    m_editorSection->setEnabled(false);
    m_assetSource.reset();
    return;
  }

  m_reloadButton->setEnabled(true);
  m_directoryLabel->setText(toQString(*m_modDirectory));
  m_editorSection->setEnabled(true);
  List<String> filesToIgnore;
  if (m_ignoreGitFiles) {
    filesToIgnore.append(R"(/\.git/)");
    filesToIgnore.append(R"(/\.gitignore$)");
    filesToIgnore.append(R"(/\.gitkeep$)");
    filesToIgnore.append(R"(/\.gitmodules$)");
    filesToIgnore.append(R"(/\.gitattributes$)");
    filesToIgnore.append(R"(/\.github/)");
    filesToIgnore.append(R"(/\.gitlab-ci\.yml$)");
  }
  m_assetSource = DirectoryAssetSource(*m_modDirectory, filesToIgnore);

  JsonObject metadata = m_assetSource->metadata();
  m_nameEditor->setText(toQString(metadata.value("name", "").toString()));
  m_titleEditor->setText(toQString(metadata.value("friendlyName", "").toString()));
  m_authorEditor->setText(toQString(metadata.value("author", "").toString()));
  m_versionEditor->setText(toQString(metadata.value("version", "").toString()));
  m_fileNameEditor->setText(toQString(metadata.value("pakName", "").toString()));
  m_descriptionEditor->setPlainText(toQString(metadata.value("description", "").toString()));

  for (auto pair : m_categorySelectors)
    pair.second->setChecked(false);

  auto tagString = metadata.value("tags", "").toString();
  auto tagList = tagString.split('|');
  for (auto tag : tagList) {
    if (m_categorySelectors.contains(tag))
      m_categorySelectors[tag]->setChecked(true);
  }

  String modId = metadata.value("steamContentId", "").toString();
  m_modIdLabel->setText(toQString(strf("<a href=\"steam://url/CommunityFilePage/{}\">{}</a>", modId, modId)));

  QFile previewFile(toQString(previewPath()));
  if (previewFile.open(QIODevice::ReadOnly))
    showPreview(previewFile.readAll());
  else
    showPreview({});
}

void ModUploader::selectPreview() {
  if (!m_modDirectory)
    return;

  QString image = QFileDialog::getOpenFileName(
      this, "Select a mod preview image", "", "Images (*.png *.jpg *.jpeg *.gif *.PNG *.JPG *.JPEG *.GIF)");
  if (image.isEmpty())
    return;

  QFile imageFile(image);
  if (!imageFile.open(QIODevice::ReadOnly)) {
    QMessageBox::critical(this, "Error", "Could not open preview image: " + imageFile.errorString());
    return;
  }

  if (imageFile.size() >= MaxPreviewSize) {
    QMessageBox::critical(this, "Error", PreviewTooLargeMessage);
    return;
  }

  QByteArray imageData = imageFile.readAll();
  imageFile.close();

  if (!isSteamPreviewFormat(imageData)) {
    QMessageBox::critical(this, "Error", "The preview image must be a PNG, JPEG or GIF file");
    return;
  }

  // Copy the file as is, so that GIFs stay animated and JPEGs don't grow.
  QFile previewFile(toQString(previewPath()));
  if (!previewFile.open(QIODevice::WriteOnly) || previewFile.write(imageData) != imageData.size() || !previewFile.flush()) {
    QMessageBox::critical(this, "Error", "Could not save preview image: " + previewFile.errorString());
    return;
  }

  showPreview(imageData);
}

String ModUploader::previewPath() const {
  return File::relativeTo(*m_modDirectory, "_previewimage");
}

void ModUploader::showPreview(QByteArray const& imageData) {
  m_previewImageLabel->clear();
  delete m_previewMovie;
  m_previewMovie = nullptr;

  if (imageData.isEmpty())
    return;

  QImage image = QImage::fromData(imageData);
  if (image.isNull()) {
    m_previewImageLabel->setText("(can't be shown here, but will be uploaded)");
    return;
  }

  QSize shownSize = image.size();
  if (shownSize.width() > MaxShownPreviewSize || shownSize.height() > MaxShownPreviewSize)
    shownSize.scale(MaxShownPreviewSize, MaxShownPreviewSize, Qt::KeepAspectRatio);

  if (imageData.startsWith("GIF8")) {
    m_previewMovie = new QMovie(this);
    auto buffer = new QBuffer(m_previewMovie);
    buffer->setData(imageData);
    buffer->open(QIODevice::ReadOnly);
    m_previewMovie->setDevice(buffer);
    m_previewMovie->setScaledSize(shownSize);
    m_previewImageLabel->setMovie(m_previewMovie);
    m_previewMovie->start();
  } else {
    m_previewImageLabel->setPixmap(
        QPixmap::fromImage(image.scaled(shownSize, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
  }
}

void ModUploader::writeMetadata() {
  if (!m_assetSource)
    return;

  auto metadata = m_assetSource->metadata();
  auto setMetadata = [&metadata](String const& key, String const& value) {
    if (value.empty())
      metadata.remove(key);
    else
      metadata[key] = value;
  };

  setMetadata("name", toSString(m_nameEditor->text()));
  setMetadata("friendlyName", toSString(m_titleEditor->text()));
  setMetadata("author", toSString(m_authorEditor->text()));
  setMetadata("version", toSString(m_versionEditor->text()));
  setMetadata("pakName", toSString(m_fileNameEditor->text().trimmed()));
  setMetadata("description", toSString(m_descriptionEditor->toPlainText()));

  auto tagList = StringList();
  for (auto pair : m_categorySelectors) {
    if (pair.second->isChecked())
      tagList.append(pair.first);
  }
  auto tagString = tagList.join("|");
  setMetadata("tags", tagString);

  m_assetSource->setMetadata(metadata);
}

void ModUploader::resetModId() {
  m_modIdLabel->setText("");
  auto metadata = m_assetSource->metadata();
  metadata.remove("steamContentId");
  m_assetSource->setMetadata(metadata);
}

void ModUploader::uploadToSteam() {
  if (!m_modDirectory)
    return;

  QProgressDialog progress("Uploading to Steam...", "", 0, 0, this);
  progress.setWindowModality(Qt::WindowModal);
  progress.setCancelButton(nullptr);
  progress.setAutoReset(false);
  progress.show();

  if (m_assetSource->assetPaths().empty()) {
    QMessageBox::critical(this, "Error", "Cannot upload, mod has no content");
    return;
  }

  auto pakName = pakFileName(m_fileNameEditor->text());
  if (!pakName) {
    QMessageBox::critical(this, "Error",
        "The file name can't be used. It must not start with \".\" or \"_\", or contain any of these characters: < > : \" / \\ | ? *");
    return;
  }

  bool hasPreview = File::isFile(previewPath());
  if (hasPreview && QFile(toQString(previewPath())).size() >= MaxPreviewSize) {
    QMessageBox::critical(this, "Error", PreviewTooLargeMessage);
    return;
  }

  m_steamItemCreateResult = {};
  m_steamItemSubmitResult = {};

  JsonObject metadata = m_assetSource->metadata();
  String modIdString = metadata.value("steamContentId", "").toString();
  if (modIdString.empty()) {
    CCallResult<ModUploader, CreateItemResult_t> callResultCreate;
    callResultCreate.Set(SteamUGC()->CreateItem(SteamUtils()->GetAppID(), k_EWorkshopFileTypeCommunity),
        this, &ModUploader::onSteamCreateItem);

    progress.setLabelText("Creating new Steam UGC Item");
    while (!m_steamItemCreateResult) {
      QApplication::processEvents();
      SteamAPI_RunCallbacks();
      Thread::sleep(20);
    }

    if (m_steamItemCreateResult->second) {
      QMessageBox::critical(this, "Error", "There was an IO error creating a new Steam UGC item");
      return;
    }

    if (m_steamItemCreateResult->first.m_bUserNeedsToAcceptWorkshopLegalAgreement) {
      QMessageBox::critical(this, "Error", "The current Steam user has not agreed to the workshop legal agreement");
      return;
    }

    if (m_steamItemCreateResult->first.m_eResult == k_EResultInsufficientPrivilege) {
      QMessageBox::critical(this, "Error", "Insufficient privileges to create a new Steam UGC item");
      return;
    }

    if (m_steamItemCreateResult->first.m_eResult != k_EResultOK) {
      QMessageBox::critical(this, "Error", strf("Error creating new Steam UGC Item ({})", (int)m_steamItemCreateResult->first.m_eResult).c_str());
      return;
    }

    modIdString = toString(m_steamItemCreateResult->first.m_nPublishedFileId);
    String modUrl = strf("steam://url/CommunityFilePage/{}", modIdString);

    metadata.set("steamContentId", modIdString);
    metadata.set("link", modUrl);
    m_assetSource->setMetadata(metadata);

    m_modIdLabel->setText(toQString(strf("<a href=\"{}\">{}</a>", modUrl, modIdString)));
  }

  String steamUploadDir = File::temporaryDirectory();
  auto progressCallback = [&progress](size_t i, size_t total, String, String assetPath) {
    progress.setLabelText(toQString(strf("Packing '{}'", assetPath)));
    progress.setMaximum(total);
    progress.setValue(i);
    QApplication::processEvents();
  };

  String packedPath = File::relativeTo(steamUploadDir, *pakName);
  PackedAssetSource::build(*m_assetSource, packedPath, {}, progressCallback);

  PublishedFileId_t modId = lexicalCast<PublishedFileId_t>(modIdString);

  UGCUpdateHandle_t updateHandle = SteamUGC()->StartItemUpdate(SteamUtils()->GetAppID(), modId);
  SteamUGC()->SetItemTitle(updateHandle, toSString(m_titleEditor->text()).utf8Ptr());
  SteamUGC()->SetItemDescription(updateHandle, toSString(m_descriptionEditor->toPlainText()).utf8Ptr());
  if (hasPreview)
    SteamUGC()->SetItemPreview(updateHandle, previewPath().utf8Ptr());
  SteamUGC()->SetItemContent(updateHandle, steamUploadDir.utf8Ptr());

  // construct tags
  auto tagList = StringList();
  for (auto entry : m_categorySelectors.pairs()) {
    if (entry.second->isChecked())
      tagList.append(entry.first);
  }
  const char** tagStrings = new const char*[tagList.size()];
  for (int i = 0; i < tagList.size(); ++i) {
    tagStrings[i] = tagList[i].utf8Ptr();
  }
  // This Windows-specific idiocy - not properly assigning something to a
  // variable before using it - is why there was no Steam Workshop uploader for Linux. Until now, that is.
  SteamParamStringArray_t steamStringArray = SteamParamStringArray_t{tagStrings, (int32_t)tagList.size()};
  SteamUGC()->SetItemTags(updateHandle, &steamStringArray);

  CCallResult<ModUploader, SubmitItemUpdateResult_t> callResultSubmit;
  callResultSubmit.Set(SteamUGC()->SubmitItemUpdate(updateHandle, nullptr),
      this, &ModUploader::onSteamSubmitItem);

  progress.setLabelText("Updating Steam UGC Item");
  while (!m_steamItemSubmitResult) {
    uint64 bytesProcessed;
    uint64 bytesTotal;
    SteamUGC()->GetItemUpdateProgress(updateHandle, &bytesProcessed, &bytesTotal);
    progress.setMaximum(bytesTotal);
    progress.setValue(bytesProcessed);
    QApplication::processEvents();
    SteamAPI_RunCallbacks();
    Thread::sleep(20);
  }

  File::removeDirectoryRecursive(steamUploadDir);

  if (m_steamItemSubmitResult->second) {
    QMessageBox::critical(this, "Error", "There was an IO error submitting changes to the Steam UGC item");
    return;
  }

  if (m_steamItemSubmitResult->first.m_bUserNeedsToAcceptWorkshopLegalAgreement) {
    QMessageBox::critical(this, "Error", "The current Steam user has not agreed to the workshop legal agreement");
    return;
  }

  if (m_steamItemSubmitResult->first.m_eResult != k_EResultOK) {
    QMessageBox::critical(this, "Error", strf("Error submitting changes to the Steam UGC item ({})", (int)m_steamItemSubmitResult->first.m_eResult).c_str());
    return;
  }
}

void ModUploader::onSteamCreateItem(CreateItemResult_t* result, bool ioFailure) {
  m_steamItemCreateResult = make_pair(*result, ioFailure);
}

void ModUploader::onSteamSubmitItem(SubmitItemUpdateResult_t* result, bool ioFailure) {
  m_steamItemSubmitResult = make_pair(*result, ioFailure);
}

}
