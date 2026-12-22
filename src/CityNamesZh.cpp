#include "CityNamesZh.h"

#include <map>
#include <string>
#include <cstring>
#include <cstdio>
#include <cctype>

// 文明6 的城市在存档里是本地化键，例如 LOC_CITY_NAME_BERLIN。界面要显示中文，
// 就只能自己带一张译名表：键是键的后缀（大写，忽略空格下划线连字符），值是中文
// 通行译名。表按文明分组，只收常见且译名稳定的城市；表里没有的城市保留原名，
// 需要时用 city_names_zh.txt 补，不必重新编译。

struct CityNameZhEntry
{
    const char* key;
    const char* zh;
};

static const CityNameZhEntry kCityNames[] =
{
    // 美国
    { "WASHINGTON",     "华盛顿" },
    { "NEWYORK",        "纽约" },
    { "PHILADELPHIA",   "费城" },
    { "BOSTON",         "波士顿" },
    { "ATLANTA",        "亚特兰大" },
    { "CHICAGO",        "芝加哥" },
    { "SEATTLE",        "西雅图" },
    { "SANFRANCISCO",   "旧金山" },
    { "LOSANGELES",     "洛杉矶" },
    { "HOUSTON",        "休斯顿" },
    { "MIAMI",          "迈阿密" },
    { "DALLAS",         "达拉斯" },
    { "DENVER",         "丹佛" },
    { "DETROIT",        "底特律" },
    { "LASVEGAS",       "拉斯维加斯" },
    { "NEWORLEANS",     "新奥尔良" },
    { "PHOENIX",        "凤凰城" },
    { "PORTLAND",       "波特兰" },
    { "STLOUIS",        "圣路易斯" },
    { "SANDIEGO",       "圣迭戈" },
    { "BUFFALO",        "布法罗" },
    { "CLEVELAND",      "克利夫兰" },
    { "KANSASCITY",     "堪萨斯城" },
    { "SACRAMENTO",     "萨克拉门托" },
    { "BALTIMORE",      "巴尔的摩" },
    { "CINCINNATI",     "辛辛那提" },
    { "PITTSBURGH",     "匹兹堡" },
    { "SALTLAKECITY",   "盐湖城" },
    { "ORLANDO",        "奥兰多" },
    { "MINNEAPOLIS",    "明尼阿波利斯" },

    // 阿拉伯
    { "MECCA",          "麦加" },
    { "MEDINA",         "麦地那" },
    { "BAGHDAD",        "巴格达" },
    { "NAJRAN",         "奈季兰" },
    { "DAMASCUS",       "大马士革" },
    { "KUFAH",          "库法" },
    { "BASRA",          "巴士拉" },
    { "ADEN",           "亚丁" },
    { "CAIRO",          "开罗" },
    { "JERUSALEM",      "耶路撒冷" },
    { "MOSUL",          "摩苏尔" },
    { "ALEPPO",         "阿勒颇" },
    { "SANAA",          "萨那" },
    { "HATTIN",         "哈丁" },
    { "TABUK",          "塔布克" },
    { "AQABA",          "亚喀巴" },
    { "TAIF",           "塔伊夫" },
    { "ISFAHAN",        "伊斯法罕" },
    { "KIRKUK",         "基尔库克" },
    { "NABLUS",         "纳布卢斯" },
    { "HOMS",           "霍姆斯" },
    { "HADHRAMAUT",     "哈德拉毛" },
    { "ANJAR",          "安贾尔" },
    { "FEZ",            "非斯" },
    { "RABAT",          "拉巴特" },
    { "MARRAKESH",      "马拉喀什" },
    { "TUNIS",          "突尼斯" },
    { "TRIPOLI",        "的黎波里" },
    { "ALGIERS",        "阿尔及尔" },
    { "ORAN",           "奥兰" },

    // 阿兹特克
    { "TENOCHTITLAN",   "特诺奇蒂特兰" },
    { "TEXCOCO",        "特斯科科" },
    { "TLACOPAN",       "特拉科潘" },
    { "TEOTIHUACAN",    "特奥蒂瓦坎" },
    { "TULA",           "图拉" },
    { "TLAXCALA",       "特拉斯卡拉" },
    { "CHOLULA",        "乔卢拉" },
    { "XOCHICALCO",     "霍奇卡尔科" },
    { "TLATELOLCO",     "特拉特洛尔科" },
    { "MALINALCO",      "马利纳尔科" },
    { "TAMUIN",         "塔穆因" },
    { "TZINTZUNTZAN",   "钦聪灿" },
    { "ATZCAPOTZALCO",  "阿斯卡波察尔科" },

    // 巴西
    { "SAOPAULO",       "圣保罗" },
    { "RIODEJANEIRO",   "里约热内卢" },
    { "SALVADOR",       "萨尔瓦多" },
    { "BRASILIA",       "巴西利亚" },
    { "MANAUS",         "马瑙斯" },
    { "FORTALEZA",      "福塔莱萨" },
    { "RECIFE",         "累西腓" },
    { "PORTOALEGRE",    "阿雷格里港" },
    { "BELEMHORIZONTE", "贝洛奥里藏特" },
    { "CURITIBA",       "库里蒂巴" },
    { "BELEM",          "贝伦" },
    { "GOIANIA",        "戈亚尼亚" },
    { "CAMPINAS",       "坎皮纳斯" },

    // 中国
    { "XIAN",           "西安" },
    { "BEIJING",        "北京" },
    { "TAIYUAN",        "太原" },
    { "CHENGDU",        "成都" },
    { "JIAODONG",       "胶东" },
    { "CHANGSHA",       "长沙" },
    { "LONGXI",         "陇西" },
    { "GUANGZHOU",      "广州" },
    { "HANDAN",         "邯郸" },
    { "SHENYANG",       "沈阳" },
    { "SHANGHAI",       "上海" },
    { "WUHAN",          "武汉" },
    { "YIYANG",         "益阳" },
    { "XIURONG",        "秀容" },
    { "CHEN",           "陈" },
    { "XINGZHOU",       "邢州" },
    { "QUXIAN",         "渠县" },
    { "NANJING",        "南京" },
    { "LANGFANG",       "廊坊" },
    { "LINZI",          "临淄" },
    { "JIUJIANG",       "九江" },
    { "KAIFENG",        "开封" },
    { "XUZHOU",         "徐州" },
    { "HEFEI",          "合肥" },
    { "XINZHENG",       "新郑" },
    { "LUAN",           "六安" },
    { "QUFU",           "曲阜" },
    { "JIANGZHOU",      "江州" },
    { "LUOYANG",        "洛阳" },
    { "YINGCHUAN",      "银川" },

    // 埃及
    { "THEBES",         "底比斯" },
    { "MEMPHIS",        "孟菲斯" },
    { "HELIOPOLIS",     "赫利奥波利斯" },
    { "ELEPHANTINE",    "象岛" },
    { "THINIS",         "提尼斯" },
    { "BYBLOS",         "比布鲁斯" },
    { "BUBASIS",        "布巴斯提斯" },
    { "HERAKLEOPOLIS",  "赫拉克利奥波利斯" },
    { "ABYDOS",         "阿拜多斯" },
    { "EDFU",           "埃德夫" },
    { "PIRAMSES",       "皮拉美西斯" },
    { "ATHRIBIS",       "阿特里比斯" },
    { "HIERACONPOLIS",  "希拉孔波利斯" },
    { "AKHETATEN",      "阿赫塔顿" },
    { "TANIS",          "塔尼斯" },

    // 英国
    { "LONDON",         "伦敦" },
    { "YORK",           "约克" },
    { "CANTERBURY",     "坎特伯雷" },
    { "COVENTRY",       "考文垂" },
    { "WARWICK",        "华威" },
    { "NEWCASTLE",      "纽卡斯尔" },
    { "OXFORD",         "牛津" },
    { "LIVERPOOL",      "利物浦" },
    { "DOVER",          "多佛" },
    { "BRIGHTON",       "布莱顿" },
    { "NORWICH",        "诺里奇" },
    { "LEEDS",          "利兹" },
    { "BRISTOL",        "布里斯托" },
    { "PLYMOUTH",       "普利茅斯" },
    { "HASTINGS",       "黑斯廷斯" },
    { "NOTTINGHAM",     "诺丁汉" },
    { "CAMBRIDGE",      "剑桥" },

    // 法国
    { "PARIS",          "巴黎" },
    { "ORLEANS",        "奥尔良" },
    { "LYON",           "里昂" },
    { "TROYES",         "特鲁瓦" },
    { "TOURS",          "图尔" },
    { "MARSEILLE",      "马赛" },
    { "ROUEN",          "鲁昂" },
    { "GRENOBLE",       "格勒诺布尔" },
    { "DIJON",          "第戎" },
    { "NANTES",         "南特" },
    { "BORDEAUX",       "波尔多" },
    { "TOULOUSE",       "图卢兹" },
    { "AVIGNON",        "阿维尼翁" },
    { "RENNES",         "雷恩" },
    { "STRASBOURG",     "斯特拉斯堡" },

    // 德国
    { "AACHEN",         "亚琛" },
    { "BERLIN",         "柏林" },
    { "COLOGNE",        "科隆" },
    { "MAINZ",          "美因茨" },
    { "MUNICH",         "慕尼黑" },
    { "HAMBURG",        "汉堡" },
    { "FRANKFURT",      "法兰克福" },
    { "HEIDELBERG",     "海德堡" },
    { "NUREMBERG",      "纽伦堡" },
    { "DRESDEN",        "德累斯顿" },
    { "STUTTGART",      "斯图加特" },
    { "HANOVER",        "汉诺威" },
    { "BONN",           "波恩" },
    { "LEIPZIG",        "莱比锡" },
    { "BREMEN",         "不来梅" },

    // 希腊
    { "ATHENS",         "雅典" },
    { "SPARTA",         "斯巴达" },
    { "CORINTH",        "科林斯" },
    { "MYCENAE",        "迈锡尼" },
    { "PHARSALOS",      "法萨卢斯" },
    { "EPHESUS",        "以弗所" },
    { "HALICARNASSUS",  "哈利卡纳苏斯" },
    { "RHODES",         "罗得岛" },
    { "KNOSSOS",        "克诺索斯" },
    { "ARGOS",          "阿尔戈斯" },
    { "MILETUS",        "米利都" },
    { "THESSALONICA",   "塞萨洛尼基" },
    { "SAMOS",          "萨摩斯" },

    // 印度
    { "DELHI",          "德里" },
    { "MUMBAI",         "孟买" },
    { "VIJAYANAGARA",   "维查耶纳伽尔" },
    { "PATALIPUTRA",    "华氏城" },
    { "VARANASI",       "瓦拉纳西" },
    { "MADURAI",        "马杜赖" },
    { "KOLKATA",        "加尔各答" },
    { "CHENNAI",        "金奈" },

    // 日本
    { "KYOTO",          "京都" },
    { "OSAKA",          "大阪" },
    { "TOKYO",          "东京" },
    { "ICHIJO",         "一条" },
    { "NAGOYA",         "名古屋" },
    { "KAGOSHIMA",      "鹿儿岛" },
    { "NARA",           "奈良" },
    { "NAGASAKI",       "长崎" },
    { "SENDAI",         "仙台" },
    { "KOBE",           "神户" },
    { "HAKODATE",       "函馆" },
    { "HIMEJI",         "姬路" },
    { "FUKUOKA",        "福冈" },

    // 刚果
    { "MBANZAKONGO",    "姆班扎刚果" },
    { "LUANDA",         "罗安达" },
    { "MBUJIMAYI",      "姆布吉马伊" },
    { "KABINDA",        "卡宾达" },

    // 挪威
    { "NIDAROS",        "尼达罗斯" },
    { "BERGEN",         "卑尔根" },
    { "OSLO",           "奥斯陆" },
    { "STAVANGER",      "斯塔万格" },
    { "TRONDHEIM",      "特隆赫姆" },
    { "TONSBERG",       "滕斯贝格" },
    { "HAMMERFEST",     "哈默菲斯特" },
    { "KRISTIANSAND",   "克里斯蒂安桑" },

    // 罗马
    { "ROME",           "罗马" },
    { "OSTIA",          "奥斯提亚" },
    { "ANTIUM",         "安提乌姆" },
    { "CUMAE",          "库迈" },
    { "NEAPOLIS",       "那不勒斯" },
    { "RAVENNA",        "拉文纳" },
    { "ARRETIUM",       "阿雷佐" },
    { "MILAN",          "米兰" },
    { "VENICE",         "威尼斯" },
    { "VERONA",         "维罗纳" },
    { "FLORENCE",       "佛罗伦萨" },
    { "PUTEOLI",        "波佐利" },
    { "BRUNDISIUM",     "布林迪西" },
    { "SYRACUSE",       "锡拉库萨" },

    // 俄罗斯
    { "MOSCOW",         "莫斯科" },
    { "STPETERSBURG",   "圣彼得堡" },
    { "NOVGOROD",       "诺夫哥罗德" },
    { "ROSTOV",         "罗斯托夫" },
    { "YAROSLAVL",      "雅罗斯拉夫尔" },
    { "KIEV",           "基辅" },
    { "VLADIMIR",       "弗拉基米尔" },
    { "SMOLENSK",       "斯摩棱斯克" },
    { "TVER",           "特维尔" },
    { "KAZAN",          "喀山" },
    { "VORONEZH",       "沃罗涅日" },
    { "PSKOV",          "普斯科夫" },

    // 西班牙
    { "MADRID",         "马德里" },
    { "BARCELONA",      "巴塞罗那" },
    { "SEVILLE",        "塞维利亚" },
    { "CORDOBA",        "科尔多瓦" },
    { "TOLEDO",         "托莱多" },
    { "VALENCIA",       "巴伦西亚" },
    { "ZARAGOZA",       "萨拉戈萨" },
    { "BILBAO",         "毕尔巴鄂" },
    { "GRANADA",        "格拉纳达" },
    { "SANTIAGO",       "圣地亚哥" },
    { "PAMPLONA",       "潘普洛纳" },
    { "MURCIA",         "穆尔西亚" },

    // 苏美尔
    { "UR",             "乌尔" },
    { "ERIDU",          "埃利都" },
    { "NIPPUR",         "尼普尔" },
    { "LAGASH",         "拉格什" },
    { "KISH",           "基什" },
    { "UMMA",           "乌玛" },
    { "URUK",           "乌鲁克" },
    { "ISIN",           "伊辛" },
    { "LARSA",          "拉尔萨" },
    { "ADAB",           "阿达布" },
    { "AKKAD",          "阿卡德" },

    // 波兰
    { "KRAKOW",         "克拉科夫" },
    { "WARSAW",         "华沙" },
    { "GDANSK",         "格但斯克" },
    { "WROCLAW",        "弗罗茨瓦夫" },
    { "LODZ",           "罗兹" },
    { "POZNAN",         "波兹南" },
    { "LUBLIN",         "卢布林" },
    { "KATOWICE",       "卡托维兹" },
    { "BYDGOSZCZ",      "比得哥什" },
    { "SZCZECIN",       "什切青" },

    // 澳大利亚
    { "CANBERRA",       "堪培拉" },
    { "SYDNEY",         "悉尼" },
    { "MELBOURNE",      "墨尔本" },
    { "BRISBANE",       "布里斯班" },
    { "PERTH",          "珀斯" },
    { "ADELAIDE",       "阿德莱德" },
    { "HOBART",         "霍巴特" },
    { "DARWIN",         "达尔文" },

    // 波斯
    { "PERSEPOLIS",     "波斯波利斯" },
    { "PASARGADAE",     "帕萨尔加德" },
    { "TARSUS",         "塔尔苏斯" },
    { "GORDIUM",        "戈尔迪乌姆" },
    { "BACTRA",         "巴克特拉" },
    { "SARDIS",         "萨第斯" },
    { "ECTABANA",       "埃克巴坦那" },
    { "SUSA",           "苏萨" },
    { "HAMADAN",        "哈马丹" },
    { "RAYY",           "雷伊" },
    { "SHIRAZ",         "设拉子" },

    // 努比亚
    { "MEROE",          "麦罗埃" },
    { "NAPATA",         "纳帕塔" },
    { "KERMA",          "克尔马" },
    { "DONGOLA",        "栋古拉" },

    // 马其顿
    { "PELLA",          "佩拉" },
    { "AIGAI",          "埃加伊" },
    { "AMPHIPOLIS",     "安菲波利斯" },
    { "OLYNTHUS",       "奥林索斯" },
    { "VERGINA",        "维尔吉纳" },

    // 荷兰
    { "AMSTERDAM",      "阿姆斯特丹" },
    { "ROTTERDAM",      "鹿特丹" },
    { "UTRECHT",        "乌得勒支" },
    { "NIJMEGEN",       "奈梅亨" },
    { "GROENINGEN",     "格罗宁根" },
    { "HAARLEM",        "哈勒姆" },
    { "LEIDEN",         "莱顿" },
    { "MAASTRICHT",     "马斯特里赫特" },

    // 蒙古
    { "KARAKORUM",      "哈拉和林" },
    { "BESHBALIK",      "别失八里" },
    { "XANADU",         "上都" },

    // 苏格兰
    { "EDINBURGH",      "爱丁堡" },
    { "STIRLING",       "斯特灵" },
    { "GLASGOW",        "格拉斯哥" },
    { "ABERDEEN",       "阿伯丁" },
    { "DUNDEE",         "邓迪" },
    { "INVERNESS",      "因弗内斯" },

    // 匈牙利
    { "BUDA",           "布达" },
    { "PEST",           "佩斯" },
    { "SZEGED",         "塞格德" },
    { "DEBRECEN",       "德布勒森" },
    { "ESZTERGOM",      "埃斯泰尔戈姆" },

    // 加拿大
    { "OTTAWA",         "渥太华" },
    { "TORONTO",        "多伦多" },
    { "MONTREAL",       "蒙特利尔" },
    { "VANCOUVER",      "温哥华" },
    { "QUEBECCITY",     "魁北克城" },
    { "CALGARY",        "卡尔加里" },
    { "EDMONTON",       "埃德蒙顿" },
    { "WINNIPEG",       "温尼伯" },

    // 印加
    { "CUZCO",          "库斯科" },
    { "TIWANAKU",       "蒂瓦纳库" },

    // 马里
    { "TIMBUKTU",       "通布图" },
    { "DJENNE",         "杰内" },
    { "GAO",            "加奥" },
    { "SANKORE",        "桑科雷" },

    // 腓尼基
    { "TYRE",           "提尔" },
    { "SIDON",          "西顿" },

    // 奥斯曼
    { "ISTANBUL",       "伊斯坦布尔" },
    { "EDIRNE",         "埃迪尔内" },
    { "ANKARA",         "安卡拉" },

    // 瑞典
    { "STOCKHOLM",      "斯德哥尔摩" },
    { "UPPSALA",        "乌普萨拉" },
    { "GOTEBORG",       "哥德堡" },

    // 格鲁吉亚
    { "TIFLIS",         "第比利斯" },
    { "KUTAISI",        "库塔伊西" },

    // 大哥伦比亚
    { "BOGOTA",         "波哥大" },
    { "QUITO",          "基多" },
    { "CARACAS",        "加拉加斯" },

    // 埃塞俄比亚
    { "AKSUM",          "阿克苏姆" },
    { "GONDAR",         "贡德尔" },

    // 巴比伦
    { "BABYLON",        "巴比伦" },
    { "NINEVEH",        "尼尼微" },

    // 拜占庭
    { "CONSTANTINOPLE", "君士坦丁堡" },
    { "NICAEA",         "尼西亚" },

    // 葡萄牙
    { "LISBON",         "里斯本" },
    { "PORTO",          "波尔图" },
    { "COIMBRA",        "科英布拉" },

    // 朝鲜
    { "SEOUL",          "首尔" },
    { "GYEONGJU",       "庆州" },

    // 越南
    { "HANOI",          "河内" },
    { "HUE",            "顺化" },

    // 高棉
    { "YASODHARAPURA",  "耶输陀罗补罗" },

    // 印尼
    { "MAJAPAHIT",      "满者伯夷" },

    // 高卢
    { "BIBRACTE",       "比布拉克特" },

    // 城邦
    { "MITLA",          "米特拉" },
    { "HATTUSA",        "哈图沙" },
    { "KANDY",          "康提" },
    { "BRUSSELS",       "布鲁塞尔" },
    { "GENEVA",         "日内瓦" },
    { "VALLETTA",       "瓦莱塔" },
    { "ZANZIBAR",       "桑给巴尔" },
    { "CAHOKIA",        "卡霍基亚" },
    { "MOHENJODARO",    "摩亨佐达罗" },
    { "KABUL",          "喀布尔" },
    { "YEREVAN",        "埃里温" },
    { "VILNIUS",        "维尔纽斯" },
    { "PRESLAV",        "普雷斯拉夫" },
    { "CARTHAGE",       "迦太基" },
    { "KUMASI",         "库马西" },
    { "HONGKONG",       "香港" },
    { "JAKARTA",        "雅加达" },
    { "AYUTTHAYA",      "阿瑜陀耶" },
    { "MUSCAT",         "马斯喀特" },
    { "LAVENTA",        "拉文塔" },
    { "NANMADOL",       "南马都尔" },
    { "ANTANANARIVO",   "塔那那利佛" },
    { "BUENOSAIRES",    "布宜诺斯艾利斯" },
    { "ARMAGH",         "阿马" },
    { "BOLOGNA",        "博洛尼亚" },
};

// 归一化：转大写，丢掉空格、下划线、连字符和点。遇到非 ASCII 字节就判为“已经
// 是本地名字”（中文、日文…），不查表，原样显示。
static bool NormalizeKey(const char* in, std::string& out)
{
    out.clear();
    if (!in)
        return false;
    for (const char* p = in; *p; p++)
    {
        const unsigned char ch = (unsigned char)*p;
        if (ch >= 0x80)
            return false;
        if (ch == ' ' || ch == '_' || ch == '-' || ch == '.' || ch == '\'' || ch == '\t')
            continue;
        out.push_back((char)toupper(ch));
    }
    return !out.empty();
}

// LOC_CITY_NAME_BERLIN / LOC_CIVILIZATION_MITLA_NAME 这类完整键再兜一次底
static void StripLocAffixes(std::string& key)
{
    static const char* prefixes[] = { "LOCCITYNAME", "LOCCITY", "LOCCIVILIZATION", "LOCCIV" };
    for (int i = 0; i < 4; i++)
    {
        const size_t len = strlen(prefixes[i]);
        if (key.size() > len && key.compare(0, len, prefixes[i]) == 0)
        {
            key.erase(0, len);
            break;
        }
    }
    if (key.size() > 4 && key.compare(key.size() - 4, 4, "NAME") == 0)
        key.erase(key.size() - 4);
}

static std::map<std::string, std::string>& CityTable()
{
    static std::map<std::string, std::string> table;
    static bool bBuilt = false;
    if (!bBuilt)
    {
        bBuilt = true;
        const int count = (int)(sizeof(kCityNames) / sizeof(kCityNames[0]));
        for (int i = 0; i < count; i++)
            table[kCityNames[i].key] = kCityNames[i].zh;
    }
    return table;
}

const char* CityNameZh(const char* name)
{
    std::string key;
    if (!NormalizeKey(name, key))
        return NULL;

    std::map<std::string, std::string>& table = CityTable();
    std::map<std::string, std::string>::const_iterator it = table.find(key);
    if (it == table.end())
    {
        std::string stripped = key;
        StripLocAffixes(stripped);
        if (stripped != key)
            it = table.find(stripped);
    }
    if (it == table.end())
        return NULL;
    return it->second.c_str();
}

void CityNamesZhLoadOverrides(const char* path)
{
    FILE* file = NULL;
    if (fopen_s(&file, path, "rb") != 0 || !file)
        return;

    char line[1024];
    while (fgets(line, sizeof(line), file))
    {
        char* s = line;
        while (*s == ' ' || *s == '\t')
            s++;
        if (*s == '#' || *s == '\r' || *s == '\n' || !*s)
            continue;
        char* eq = strchr(s, '=');
        if (!eq)
            continue;
        *eq = 0;

        std::string value(eq + 1);
        while (!value.empty() && (value[value.size() - 1] == '\r' || value[value.size() - 1] == '\n' ||
            value[value.size() - 1] == ' ' || value[value.size() - 1] == '\t'))
            value.erase(value.size() - 1);

        std::string key;
        if (value.empty() || !NormalizeKey(s, key))
            continue;
        CityTable()[key] = value;
    }
    fclose(file);
}

const char* CityNamesZhGlyphs()
{
    // 图集只取译文里真正出现的字，城市名才能在 36px 的栅格上保持锐利
    static std::string glyphs;
    glyphs.clear();
    std::map<std::string, std::string>& table = CityTable();
    for (std::map<std::string, std::string>::const_iterator it = table.begin(); it != table.end(); it++)
        glyphs += it->second;
    glyphs += "0123456789/-·";
    return glyphs.c_str();
}
