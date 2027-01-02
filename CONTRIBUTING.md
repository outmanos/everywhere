# Contributing to Everywhere

Contributions to code, documentation, and translations are welcome. Please follow the [Kind Communication Guidelines](CODE_OF_CONDUCT.md)

## Using the issue tracker

Use GitHub Issues for bugs and feature requests. Search open and closed issues first. [Everywhere issue tracker](https://github.com/outmanos/everywhere/issues)

What is planned or was done is in [docs/tickets](docs/tickets/README.md), a file for each. GitHub Issues remain the place for reports and requests.

Report security issues privately to the maintainer. [Maintainer’s GitHub profile](https://github.com/outmanos)

## Bug reports

If possible, check whether the bug still happens on the main branch. Include:

- Steps to reproduce it
- What you expected and what happened
- Your Everywhere version and operating system
- Your desktop environment and display server for GUI issues

## Feature requests

Describe the problem and how it affects your workflow. Check the roadmap for related work. [Roadmap](ROADMAP.md)

## Pull requests

Discuss larger changes in an issue first. Keep each pull request focused and match the surrounding code.

Set up the project using the build instructions, then run formatting, lint, and the tests that cover your change. Describe what you tested in the pull request. [Build instructions](DEVELOPMENT.md#build-from-source), [development checks](DEVELOPMENT.md#checks)

AI-assisted contributions are welcome. Review every change yourself and be ready to explain it.

Contributions are licensed under GPL-3.0-or-later. Keep license notices on any compatible third-party material you include. [Project license](LICENSE)

## Translations

Everywhere's translations were drafted with AI. They ship marked as drafts, and fluent speakers are what makes them right. [Translation status by language](docs/translations/README.md)

- **Suggest better wording from the app.** In **Tools > Options > General**, choose your language and click **Improve Translation...**. Pick a text and click **Suggest Better Wording...**: an issue opens with the language, the English text and the current translation filled in. Write your wording and submit it.
- **Or open an issue here.** Each language on the [status page](docs/translations/README.md) has a **Suggest** link to the translation issue form.
- **Or send a pull request.** Edit the [translation glossary](gui/translations/everywhere.json) and add the English text to your language's list in [reviewed.json](gui/translations/reviewed.json), which marks the translation as read by a fluent speaker. Check the text and access keys in the screens you changed. [Translation guide](gui/translations/README.md)
