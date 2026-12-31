#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QLibraryInfo>
#include <QLocale>
#include <QMap>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTranslator>

namespace I18n {

inline QString text(const char *source) {
    return QCoreApplication::translate("Everywhere", source);
}

inline QString text(const QString &source) {
    return source.isEmpty() ? source : text(source.toUtf8().constData());
}

// The name of a command without its access letter and dots, for the title of a message.
inline QString name(const char *source) {
    QString plain = text(source);
    static const QRegularExpression letter(QStringLiteral("\\(&.\\)"));  // as Japanese and Chinese have it, behind the word
    plain.remove(letter).remove(QLatin1Char('&'));
    while (plain.endsWith(QLatin1Char('.')) || plain.endsWith(QChar(0x2026))) plain.chop(1);
    return plain;
}

inline QMap<QString, QString> catalogs() {
    QStringList directories = {QCoreApplication::applicationDirPath() + QStringLiteral("/translations"),
                               QCoreApplication::applicationDirPath() + QStringLiteral("/../share/everywhere/translations")};
    directories += QStandardPaths::locateAll(QStandardPaths::GenericDataLocation, QStringLiteral("everywhere/translations"),
                                             QStandardPaths::LocateDirectory);
    directories.prepend(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/translations"));
    static const QRegularExpression filename(QStringLiteral("^everywhere_([a-z]{2,3}(?:_[A-Za-z0-9]+)+)\\.qm$"));
    QMap<QString, QString> found;
    for (const QString &directory : directories)
        for (const QString &file : QDir(directory).entryList({QStringLiteral("everywhere_*.qm")}, QDir::Files)) {
            const auto match = filename.match(file);
            if (match.hasMatch() && !found.contains(match.captured(1)))
                found.insert(match.captured(1), QDir(directory).absoluteFilePath(file));
        }
    return found;
}

struct Language {
    QString code;
    QString label;
};

inline QList<Language> languages(const QMap<QString, QString> &available) {
    // Native names and order from E0's General > Language list.
    static const struct { const char *code; const char *label; } canonical[] = {
        {"en_US", "English (US)"}, {"af_ZA", "Afrikaans"}, {"bs_BA", "Bosanski"},
        {"da_DK", "Dansk"}, {"de_DE", "Deutsch"}, {"en_AU", "English (AU)"}, {"en_GB", "English (UK)"},
        {"es_ES", "Español (España)"}, {"es_MX", "Español (Latinoamérica)"}, {"es_VE", "Español (Venezuela)"},
        {"et_EE", "Eesti keel"}, {"fr_FR", "Français"}, {"hr_HR", "Hrvatski"}, {"it_IT", "Italiano"},
        {"ckb_IQ", "Kurdî (Soranî)"}, {"ku_Arab_IQ", "Kûrdî (كوردی)"}, {"hu_HU", "Magyar"},
        {"nl_NL", "Nederlands"}, {"nb_NO", "Norsk bokmål"}, {"uz_UZ", "Oʻzbekcha"}, {"pl_PL", "Polski"},
        {"pt_BR", "Português (Brasil)"}, {"ro_RO", "Română"}, {"sq_AL", "Shqip"}, {"sk_SK", "Slovenčina"},
        {"sl_SI", "Slovenščina"}, {"sr_Latn_RS", "Srpski"}, {"fi_FI", "Suomi"}, {"sv_SE", "Svenska"},
        {"vi_VN", "Tiếng Việt"}, {"tr_TR", "Türkçe"}, {"cs_CZ", "Čeština"}, {"el_GR", "Ελληνικά"},
        {"bg_BG", "Български"}, {"mk_MK", "Македонски"}, {"ru_RU", "Русский"}, {"sr_Cyrl_RS", "Српски"},
        {"uk_UA", "Українська"}, {"hy_AM", "Հայերեն"}, {"he_IL", "עברית"}, {"ug_CN", "ئۇيغۇرچە"},
        {"ar_YE", "عربي"}, {"fa_IR", "فارسی"}, {"bn_BD", "বাংলা"}, {"ta_IN", "தமிழ் (India)"},
        {"th_TH", "ภาษาไทย"}, {"bo_CN", "བོད་ཡིག"}, {"ja_JP", "日本語"}, {"zh_CN", "简体中文"},
        {"zh_TW", "繁體中文"}, {"ko_KR", "한국어"},
    };
    QList<Language> result;
    auto extra = available;
    // Every language Everything supports is listed, installed or not: the Download button gets the
    // language resources from the releases page, and an uninstalled language falls back to English.
    for (const auto &entry : canonical) {
        const QString code = QString::fromLatin1(entry.code);
        extra.remove(code);
        result.append({code, QString::fromUtf8(entry.label)});
    }
    for (auto it = extra.cbegin(); it != extra.cend(); ++it) {
        const QLocale locale(it.key());
        const QString name = locale.nativeLanguageName();
        const QString territory = locale.nativeTerritoryName();
        result.append({it.key(), name.isEmpty() ? it.key() : territory.isEmpty() ? name : name + QStringLiteral(" (%1)").arg(territory)});
    }
    return result;
}

inline QString defaultLanguage(const QList<Language> &available, const QStringList &preferences = QLocale::system().uiLanguages()) {
    for (QString tag : preferences) {
        tag.replace(QLatin1Char('-'), QLatin1Char('_'));
        const QLocale requested(tag);
        if (requested.language() == QLocale::C) continue;
        for (const auto &entry : available)
            if (entry.code.compare(tag, Qt::CaseInsensitive) == 0) return entry.code;
        if (tag.count(QLatin1Char('_')) > 1)
            for (const auto &entry : available) {
                const QLocale locale(entry.code);
                if (locale.language() == requested.language() && locale.script() == requested.script() &&
                    locale.territory() == requested.territory()) return entry.code;
            }
        for (const auto &entry : available)
            if (entry.code == requested.name() && QLocale(entry.code).script() == requested.script()) return entry.code;
        for (const auto &entry : available) {
            const QLocale locale(entry.code);
            if (locale.language() == requested.language() && locale.script() == requested.script()) return entry.code;
        }
    }
    return QStringLiteral("en_US");
}

// A language's catalog: the texts drafted with AI and not yet read by a fluent speaker (build_catalogs.py lists them
// under DRAFTED_KEY), each with what the catalog says for it.
inline QList<QPair<QString, QString>> draftedTexts(const QString &code) {
    const QString file = catalogs().value(code);
    QTranslator catalog;
    if (file.isEmpty() || !catalog.load(file)) return {};
    const QString list = catalog.translate("Everywhere", "Everywhere:drafted");
    QList<QPair<QString, QString>> out;
    if (list.isEmpty()) return out;
    for (const QString &source : list.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
        out.append({source, catalog.translate("Everywhere", source.toUtf8().constData())});
    return out;
}

inline void install(QCoreApplication &app, const QString &choice) {
    const auto available = catalogs();
    const QString language = choice == QLatin1String("default") ? defaultLanguage(languages(available)) : choice;
    const bool choiceChanged = app.property("everywhereLanguageChoice").toString() != choice;
    app.setProperty("everywhereLanguageChoice", choice);
    if (app.property("everywhereDisplayLanguage").toString() == language) {
        if (choiceChanged) {
            QEvent changed(QEvent::LanguageChange);
            QCoreApplication::sendEvent(&app, &changed);
        }
        return;
    }
    app.setProperty("everywhereDisplayLanguage", language);
    for (const QString &name : {QStringLiteral("everywhereCatalog"), QStringLiteral("everywhereQtCatalog")})
        if (auto *old = app.findChild<QTranslator *>(name, Qt::FindDirectChildrenOnly)) delete old;
    auto load = [&app](const QString &name, auto loadFile) {
        auto *translator = new QTranslator(&app);
        translator->setObjectName(name);
        if (loadFile(translator)) app.installTranslator(translator);
        else delete translator;
    };
    if (language != QLatin1String("en_US")) {
        load(QStringLiteral("everywhereQtCatalog"), [&language](QTranslator *translator) {
            return translator->load(QLocale(language), QStringLiteral("qtbase"), QStringLiteral("_"),
                                    QLibraryInfo::path(QLibraryInfo::TranslationsPath));
        });
        load(QStringLiteral("everywhereCatalog"), [&available, &language](QTranslator *translator) {
            const QString file = available.value(language);
            return !file.isEmpty() && translator->load(file);
        });
    }
    QEvent changed(QEvent::LanguageChange);
    QCoreApplication::sendEvent(&app, &changed);
}

} // namespace I18n
