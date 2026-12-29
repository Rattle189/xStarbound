#ifndef STAR_MOD_UPLOADER
#define STAR_MOD_UPLOADER

#include <QMainWindow>
#include <QLabel>
#include <QListWidget>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QCheckBox>
#include <QByteArray>
#include <QMovie>

#include "steam_api.h"

#include "StarDirectoryAssetSource.hpp"
#include "StarSPlainTextEdit.hpp"

namespace Star {

class ModUploader : public QMainWindow {
  Q_OBJECT
public:
  struct ParsedArgs {
    bool addGitFiles = false;
    bool shownHelp = false;
  };

  ModUploader(ParsedArgs parsedArguments);
  ModUploader();
  static Maybe<ParsedArgs> parseArguments(int argc, char* argv[]);

private slots:
  void selectDirectory();
  void loadDirectory();
  void selectPreview();
  void writeMetadata();
  void resetModId();
  void uploadToSteam();

private:
  // Returns the path to the mod's `_previewimage`, which is uploaded to Steam as is.
  String previewPath() const;
  // Shows the given image file contents as the preview, or clears the preview if empty.
  void showPreview(QByteArray const& imageData);

  void onSteamCreateItem(CreateItemResult_t* result, bool ioFailure);
  void onSteamSubmitItem(SubmitItemUpdateResult_t* result, bool ioFailure);

  QPushButton* m_reloadButton;
  QLabel* m_directoryLabel;
  QLineEdit* m_nameEditor;
  QLineEdit* m_titleEditor;
  QLineEdit* m_authorEditor;
  QLineEdit* m_versionEditor;
  QLineEdit* m_fileNameEditor;
  SPlainTextEdit* m_descriptionEditor;
  QLabel* m_previewImageLabel;
  QMovie* m_previewMovie = nullptr;
  QLabel* m_modIdLabel;
  QWidget* m_editorSection;
  HashMap<String, QCheckBox*> m_categorySelectors;

  Maybe<String> m_modDirectory;
  Maybe<DirectoryAssetSource> m_assetSource;

  Maybe<pair<CreateItemResult_t, bool>> m_steamItemCreateResult;
  Maybe<pair<SubmitItemUpdateResult_t, bool>> m_steamItemSubmitResult;

  bool m_ignoreGitFiles = false;
};

}

#endif
