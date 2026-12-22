#pragma once

// 城市名中文译名
// 存档里存的是 "LOC_CITY_NAME_BERLIN" 这样的本地化键，界面上显示前先在这里换
// 成中文。查表不区分大小写，空格、下划线、连字符和点都忽略，所以
// "LOC_CITY_NAME_NEW_YORK"、"NEWYORK"、"New York" 都能命中同一条。
// 查不到时返回 nullptr，调用方保留原名（玩家自己改的名字、模组新增的城市、已
// 经是中文的名字都会原样显示）。
const char* CityNameZh(const char* name);

// 追加/覆盖译名：一行一条 "KEY=中文"，# 开头为注释。读取失败时什么也不做。
// 把文件放在可执行文件旁边（city_names_zh.txt）就能补上内置表没有的城市。
void CityNamesZhLoadOverrides(const char* path);

// 所有译文里出现过的字符。字体图集只按这些字形取样，城市名的中文字才够锐利。
const char* CityNamesZhGlyphs();
