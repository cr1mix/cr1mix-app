#pragma once
#include "common.h"

enum Lang { LANG_EN = 0, LANG_IT = 1, LANG_RU = 2 };
extern int g_lang;

int i18nDefault();
void i18nSet(int lang);
const std::wstring& tr(const std::wstring& s);
std::wstring trCat(const std::string& key, const std::wstring& fallback);
