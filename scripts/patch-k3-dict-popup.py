#!/usr/bin/env python3
"""Patch DictionaryWordSelectActivity.cpp at build time for Kindle 3 / DXG:
Launch our floating editorial DictionaryPopupActivity directly over the active book page
instead of replacing the screen with full-screen DictionaryDefinitionActivity.
"""

import sys


def replace_once(src: str, old: str, new: str, label: str) -> str:
    if old not in src:
        raise RuntimeError(f"K3 DictionaryWordSelectActivity hook mismatch: {label}")
    return src.replace(old, new, 1)


def main() -> None:
    if len(sys.argv) != 3:
        sys.exit("usage: patch-k3-dict-popup.py <in.cpp> <out.cpp>")

    with open(sys.argv[1], "r", encoding="utf-8") as f:
        s = f.read()

    s = replace_once(
        s,
        '#include "DictionaryDefinitionActivity.h"',
        '#include "DictionaryDefinitionActivity.h"\n'
        '#include "DictionaryPopupActivity.h"\n'
        '#include "util/HtmlToPlainText.h"',
        "include DictionaryPopupActivity.h",
    )

    s = replace_once(
        s,
        "  if (found) {\n"
        "    {\n"
        "      RenderLock lock;\n"
        "      popup = Popup::None;\n"
        "      page.reset();\n"
        "    }\n"
        "    if (SETTINGS.vocabularyHistoryEnabled &&\n"
        "        !VocabularyStore::append(vocabulary, lookupText, headword, definition, dict.definitionsAreHtml())) {\n"
        "      LOG_ERR(\"VOCAB\", \"Could not save successful dictionary lookup\");\n"
        "    }\n"
        "    auto activity = makeUniqueNoThrow<DictionaryDefinitionActivity>(renderer, mappedInput, std::move(headword),\n"
        "                                                                    std::move(definition), dict.definitionsAreHtml());\n"
        "    if (!activity || !activity->enableLookup(dict, std::move(lookupText))) {\n"
        "      LOG_ERR(\"DICT\", \"OOM: definition activity\");\n"
        "      popup = Popup::Error;\n"
        "      popupMsg = StrId::STR_DICT_LOW_MEMORY;\n"
        "      popupTime = millis();\n"
        "      requestUpdate();\n"
        "      return;\n"
        "    }\n"
        "    startActivityForResult(std::move(activity), [this](const ActivityResult& result) {\n"
        "      setResult(ActivityResult{result});\n"
        "      finish();\n"
        "    });\n"
        "    return;\n"
        "  }",
        "  if (found) {\n"
        "    std::unique_ptr<Page> bgPage;\n"
        "    {\n"
        "      RenderLock lock;\n"
        "      popup = Popup::None;\n"
        "      bgPage = std::move(page);\n"
        "    }\n"
        "    if (SETTINGS.vocabularyHistoryEnabled &&\n"
        "        !VocabularyStore::append(vocabulary, lookupText, headword, definition, dict.definitionsAreHtml())) {\n"
        "      LOG_ERR(\"VOCAB\", \"Could not save successful dictionary lookup\");\n"
        "    }\n"
        "    std::string displayDef = dict.definitionsAreHtml()\n"
        "                                 ? htmlToPlainText(std::move(definition), DICTIONARY_PLAIN_HEADWORD_MARKER)\n"
        "                                 : std::move(definition);\n"
        "    auto activity = makeUniqueNoThrow<DictionaryPopupActivity>(\n"
        "        renderer, mappedInput, std::move(bgPage), marginLeft, marginTop, fontId, std::move(headword),\n"
        "        std::move(displayDef));\n"
        "    if (!activity) {\n"
        "      LOG_ERR(\"DICT\", \"OOM: floating dictionary popup\");\n"
        "      popup = Popup::Error;\n"
        "      popupMsg = StrId::STR_DICT_LOW_MEMORY;\n"
        "      popupTime = millis();\n"
        "      requestUpdate();\n"
        "      return;\n"
        "    }\n"
        "    startActivityForResult(std::move(activity), [this](const ActivityResult& result) {\n"
        "      setResult(ActivityResult{result});\n"
        "      finish();\n"
        "    });\n"
        "    return;\n"
        "  }",
        "launch floating DictionaryPopupActivity over book page",
    )

    with open(sys.argv[2], "w", encoding="utf-8") as f:
        f.write(s)


if __name__ == "__main__":
    main()
