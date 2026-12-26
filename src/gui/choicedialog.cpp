/*****************************************************************************
* Copyright 2015-2026 Alexander Barthel alex@littlenavmap.org
*
* This program is free software: you can redistribute it and/or modify
* it under the terms of the GNU General Public License as published by
* the Free Software Foundation, either version 3 of the License, or
* (at your option) any later version.
*
* This program is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
* GNU General Public License for more details.
*
* You should have received a copy of the GNU General Public License
* along with this program.  If not, see <http://www.gnu.org/licenses/>.
*****************************************************************************/

#include "choicedialog.h"

#include "ui_choicedialog.h"
#include "gui/helphandler.h"
#include "gui/widgetstate.h"

#include <QMimeData>
#include <QPushButton>
#include <QClipboard>
#include <QDebug>
#include <QTextDocumentFragment>
#include <QCheckBox>
#include <QRadioButton>
#include <QButtonGroup>

namespace atools {
namespace gui {

const static char ID_PROPERTY[] = "button_id";

ChoiceDialog::ChoiceDialog(QWidget *parent, const QString& title, const QString& description, const QString& settingsPrefixParam,
                           const QString& helpBaseUrlParam)
  : QDialog(parent), ui(new Ui::ChoiceDialog), helpBaseUrl(helpBaseUrlParam), settingsPrefix(settingsPrefixParam)
{
  ui->setupUi(this);
  setWindowTitle(title);
  setWindowFlag(Qt::WindowContextHelpButtonHint, false);

  setWindowModality(Qt::ApplicationModal);

  ui->labelChoiceDescription->setVisible(!description.isEmpty());
  ui->labelChoiceDescription->setText(description);

  if(helpBaseUrl.isEmpty())
    // Remove help button if not requested
    ui->buttonBoxChoice->removeButton(ui->buttonBoxChoice->button(QDialogButtonBox::Help));

  ui->buttonBoxChoice->button(QDialogButtonBox::Ok)->setDefault(true);

  connect(ui->buttonBoxChoice, &QDialogButtonBox::clicked, this, &ChoiceDialog::buttonBoxClicked);
  updateButtonBoxState();
}

ChoiceDialog::~ChoiceDialog()
{
  // Save only dialog dimensions
  atools::gui::WidgetState widgetState(settingsPrefix);
  widgetState.save(this);

  delete ui;
}

void ChoiceDialog::addCheckBoxHiddenById(ChoiceDialogIdType id)
{
  addCheckBoxById(id, QString(), QString(), false /* checked*/, true /* disabled */, true /* hidden */);
}

void ChoiceDialog::addWidgetById(ChoiceDialogIdType id, QWidget *widget)
{
  widget->setObjectName(QString(widget->metaObject()->className()) % '_' % QString::number(id));
  widget->setProperty(ID_PROPERTY, id);
  index.insert(id, widget);

  // Add widget before the button box and verticalSpacerChoice
  ui->verticalLayoutScrollArea->insertWidget(-1, widget);
}

void ChoiceDialog::addCheckBoxById(ChoiceDialogIdType id, const QString& text, const QString& tooltip, bool checked, bool disabled,
                                   bool hidden)
{
  QCheckBox *button = new QCheckBox(text, this);
  button->setToolTip(tooltip);
  button->setStatusTip(tooltip);
  button->setChecked(checked);
  button->setDisabled(disabled);
  button->setHidden(hidden);
  connect(button, &QCheckBox::toggled, this, &ChoiceDialog::buttonToggledInternal);

  addWidgetById(id, button);
}

void ChoiceDialog::addRadioButtonHiddenById(ChoiceDialogIdType id, ChoiceDialogGroupType groupId)
{
  addRadioButtonById(id, groupId, QString(), QString(), false /* checked*/, true /* disabled */, true /* hidden */);
}

void ChoiceDialog::addRadioButtonById(ChoiceDialogIdType id, ChoiceDialogGroupType groupId, const QString& text, const QString& tooltip,
                                      bool checked, bool disabled, bool hidden)
{
  QRadioButton *button = new QRadioButton(text, this);
  button->setToolTip(tooltip);
  button->setStatusTip(tooltip);
  button->setChecked(checked);
  button->setDisabled(disabled);
  button->setHidden(hidden);
  connect(button, &QRadioButton::toggled, this, &ChoiceDialog::buttonToggledInternal);

  QButtonGroup *buttonGroup = buttonGroups.value(groupId);
  if(buttonGroup == nullptr)
  {
    buttonGroup = new QButtonGroup(this);
    buttonGroups.insert(groupId, buttonGroup);
  }

  buttonGroup->addButton(button);

  addWidgetById(id, button);
}

void ChoiceDialog::addLine(QFrame::Shadow shadow, int width, const QColor& color)
{
  QFrame *line;
  line = new QFrame(this);
  line->setFrameShape(QFrame::HLine);
  line->setFrameShadow(shadow);
  if(width != -1)
    // Width 0 results in one pixel line
    line->setLineWidth(width - 1);

  if(color.isValid())
    line->setStyleSheet(QStringLiteral("QFrame {color: %1}").arg(color.name()));

  ui->verticalLayoutScrollArea->insertWidget(-1, line);
}

void ChoiceDialog::addLabel(const QString& text)
{
  ui->verticalLayoutScrollArea->insertWidget(-1, new QLabel(text, this));
}

void ChoiceDialog::addSpacer()
{
  // Move button up with spacer
  ui->verticalLayoutScrollArea->addSpacerItem(new QSpacerItem(10, 10, QSizePolicy::Minimum, QSizePolicy::Expanding));
}

bool ChoiceDialog::isCheckedById(ChoiceDialogIdType id) const
{
  QAbstractButton *button = getButtonById(id);
  return button != nullptr ? (button->isChecked() && button->isEnabled()) : false;
}

void ChoiceDialog::buttonBoxClicked(QAbstractButton *button)
{
  QDialogButtonBox::StandardButton buttonType = ui->buttonBoxChoice->standardButton(button);

  if(buttonType == QDialogButtonBox::Ok)
  {
    saveState();
    accept();
  }
  else if(buttonType == QDialogButtonBox::Cancel)
    reject();
  else if(buttonType == QDialogButtonBox::Help)
  {
    if(!helpBaseUrl.isEmpty())
      atools::gui::HelpHandler::openHelpUrlWeb(this, helpOnlineUrl % helpBaseUrl, helpLanguageOnline);
  }
}

void ChoiceDialog::buttonToggledInternal(bool checked)
{
  updateButtonBoxState();
  const QAbstractButton *button = dynamic_cast<const QAbstractButton *>(sender());
  if(button != nullptr)
    emit buttonToggled(button->property(ID_PROPERTY).toLongLong(), checked);
}

void ChoiceDialog::restoreState()
{
  QList<QObject *> widgets({this});
  for(auto it = index.begin(); it != index.end(); ++it)
    widgets.append(*it);

  atools::gui::WidgetState state(settingsPrefix);
  state.setDialogOptions(true /* position */, true /* size */);
  state.restore(widgets);

  // Enable or disable ok button
  updateButtonBoxState();

  // Send signal for all check boxes and radio buttons manually since state might not have changed
  for(QWidget *widget: std::as_const(index))
  {
    const QAbstractButton *button = dynamic_cast<const QAbstractButton *>(widget);
    if(button != nullptr)
      emit buttonToggled(button->property(ID_PROPERTY).toLongLong(), button->isChecked());
  }
}

void ChoiceDialog::setOkButtonText(const QString& text)
{
  ui->buttonBoxChoice->button(QDialogButtonBox::Ok)->setText(text);
}

void ChoiceDialog::setCancelButtonText(const QString& text)
{
  ui->buttonBoxChoice->button(QDialogButtonBox::Cancel)->setText(text);
}

void ChoiceDialog::setHelpButtonText(const QString& text)
{
  ui->buttonBoxChoice->button(QDialogButtonBox::Help)->setText(text);
}

void ChoiceDialog::setDefaultButtonOk()
{
  ui->buttonBoxChoice->button(QDialogButtonBox::Ok)->setDefault(true);
}

void ChoiceDialog::setDefaultButtonCancel()
{
  ui->buttonBoxChoice->button(QDialogButtonBox::Cancel)->setDefault(true);
}

void ChoiceDialog::saveState() const
{
  QList<const QObject *> widgets({this});
  for(auto it = index.begin(); it != index.end(); ++it)
    widgets.append(*it);

  atools::gui::WidgetState state(settingsPrefix);
  state.setDialogOptions(true /* position */, true /* size */);
  state.save(widgets);
}

void ChoiceDialog::updateButtonBoxState()
{
  if(!required.isEmpty())
  {
    bool found = false;
    for(ChoiceDialogIdType i : std::as_const(required))
    {
      const QAbstractButton *button = getButtonById(i);
      if(button != nullptr && button->isChecked())
        found = true;
    }

    ui->buttonBoxChoice->button(QDialogButtonBox::Ok)->setEnabled(found);
  }
  else
    ui->buttonBoxChoice->button(QDialogButtonBox::Ok)->setEnabled(true);
}

} // namespace gui
} // namespace atools
