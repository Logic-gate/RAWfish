# Translating RAWfish-ir

Every text the app shows can be translated. The app follows the phone's
language; a language without a translation shows English.

## The files

- `app/translations/rawfish-ir.ts`: the English source of every text of the
  app (camera page, shooting menu, gallery, lens-shading assistant, engine
  messages). Kept up to date by `scripts/update-translations.sh`: do not
  translate it.
- `app/translations/rawfish-ir-LANG.ts`: one per language (the list below).
- `app/translations/settings-rawfish-ir-LANG.ts`: the page in the system
  Settings app (Settings > Apps > RAWfish-ir). It is loaded by the Settings
  app, not by RAWfish-ir, so it has its own catalogue
  (`/usr/share/translations/settings-rawfish-ir-LANG.qm`, named by
  `"translation_catalog"` in `app/settings/rawfish-ir.json`).
- `app/rawfish-ir.desktop`: the comment under the icon, `Comment[LANG]=`.

These follow docs.sailfishos.org, Reference > I18n (Application
Configuration for the app, Platform Configuration for the Settings page).

## The languages

English (the source) and 40 translations, for the languages of Sailfish OS 5.2:

- Europe: `bg` Bulgarian, `ca` Catalan, `cs` Czech, `da` Danish, `de` German,
  `el` Greek, `es` Spanish, `et` Estonian, `fi` Finnish, `fr` French, `hu`
  Hungarian, `it` Italian, `lt` Lithuanian, `lv` Latvian, `nb` Norwegian
  Bokmål, `nl` Dutch, `pl` Polish, `pt` Portuguese, `ro` Romanian, `ru`
  Russian, `sk` Slovak, `sl` Slovenian, `sv` Swedish, `tr` Turkish, `tt`
  Tatar, `uk` Ukrainian;
- Asia and America: `bn` Bengali, `gu` Gujarati, `hi` Hindi, `ja` Japanese,
  `kn` Kannada, `ml` Malayalam, `mr` Marathi, `pa` Punjabi, `pt_BR`
  Portuguese (Brazil), `ta` Tamil, `te` Telugu, `vi` Vietnamese, `zh_CN`
  Chinese (simplified), `zh_TW` Chinese (traditional, Taiwan).

A regional variant without a file of its own (Flemish, Latin American Spanish)
shows its language's. Hong Kong (`zh_HK`) shows Taiwan's text: its two files are
symbolic links to those of `zh_TW`, to be replaced by files of their own if someone
writes them.

All but French were written by an AI and not read by a native speaker: they
are checked for completeness, not for style. Corrections are welcome, Tatar
and the languages of India first of all.

## Correcting a language

Change the `<translation>` in the two files of that language. Three things to
keep:

- `%1`, `%2`, `%3` (numbers and names put in by the app), line breaks, file and
  key names;
- the same word for a control and for the texts that name it: the "level" text
  button, the menu's columns named in the Settings page (Frames, Colour NR,
  Moiré, Luma NR, Sharpen, Focus cal.), Develop, "As left";
- the length of the menu's column titles and of the camera page's buttons:
  about 9 letters, or the end fades out.

## Adding a language

1. Copy `app/translations/rawfish-ir-fr.ts` to `rawfish-ir-LANG.ts`, and
   `settings-rawfish-ir-fr.ts` to `settings-rawfish-ir-LANG.ts` (LANG as the
   phone names it: `de`, `fi`, `pt_BR`...), and set `language="LANG"` in
   each file's `<TS>` line.
2. Translate every `<translation>` (Qt Linguist opens these files, or any
   text editor). Notes for translators (`//:` in the code) appear next to
   the texts: the short forms under the menu's round buttons and the units on
   the shutter wheel must stay short.
3. Add `Comment[LANG]=` to `app/rawfish-ir.desktop`.
4. Build: every `rawfish-ir-LANG.ts` and `settings-rawfish-ir-LANG.ts` in
   `app/translations/` is compiled and installed by the package (nothing to
   declare in the project file).

## For developers

After adding or changing a text shown on screen, run
`scripts/update-translations.sh`: it updates every .ts file from all the
sources (QML, C++, the Settings page); new texts appear as unfinished in
each language. The build never modifies these files, it only compiles them.
`scripts/check-host.sh` (and the CI) fails when a text of the code is
missing from them or untranslated.

Texts shown on screen are wrapped in `qsTr()` in QML and `tr()` in C++
(allowed for applications; Jolla's own platform components use qsTrId).
Values sent to the engine (mode names, sizes, numbers) stay as they are:
only what is displayed is translated. The engine's replies and the log stay
in English.
