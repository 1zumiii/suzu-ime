// 移植自 rime-ice lua/corrector.lua（GPL-3.0）
#include "addons/corrector.h"

#include <algorithm>
#include <string>
#include <string_view>

namespace suzu::addons {
namespace {

struct Entry {
    std::string_view key;
    std::string_view text;
    std::string_view comment;
};

constexpr Entry kCorrections[] = {
    {"a mi tuo fo", "阿弥陀佛", "ē mí tuó fó"},
    {"an hui liu an", "安徽六安", "ān huī lù ān"},
    {"an hui liu an shi", "安徽六安市", "ān huī lù ān shì"},
    {"an hui sheng liu an shi", "安徽省六安市", "ān huī shěng lù ān shì"},
    {"an nai", "按耐", "按捺(nà)"},
    {"an nai bu zhu", "按耐不住", "按捺(nà)不住"},
    {"an pou", "安瓿", "安瓿(bù)"},
    {"an pou ping", "安瓿瓶", "安瓿(bù)瓶"},
    {"bai qi tun", "白𬶨豚", "bái jì tún"},
    {"bai zhe bu rao", "百折不挠", "百折不挠(náo)"},
    {"bang bu", "蚌埠", "蚌(bèng)埠"},
    {"bao lian tian wu", "暴殄天物", "暴殄(tiǎn)天物"},
    {"ben lin", "贲临", "贲(bì)临"},
    {"beng jie", "甭介", "甭价(jie)"},
    {"bi ji", "荸荠", "bí qi"},
    {"bian da", "鞭挞", "鞭挞(tà)"},
    {"bian tai", "鞭笞", "鞭笞(chī)"},
    {"biao han", "剽悍", "剽(piāo)悍"},
    {"bie jie", "别介", "别价(jie)"},
    {"bin lang", "槟榔", "bīng láng"},
    {"bo jing", "脖颈", "bó gěng"},
    {"bo jing er", "脖颈儿", "bó gěng er"},
    {"bo wen qiang shi", "博闻强识", "博闻强识(zhì)"},
    {"bo yang hu", "鄱阳湖", "鄱(pó)阳湖"},
    {"bu di", "不啻", "不啻(chì)"},
    {"can he", "掺和", "chān huo"},
    {"can huo", "掺和", "chān huo"},
    {"cao zhi", "草薙", "cǎo tì"},
    {"cao zhi jian", "草薙剑", "cǎo tì jiàn"},
    {"cao zhi jing", "草薙京", "cǎo tì jīng"},
    {"ceng jin", "曾今", "曾经"},
    {"chan he", "掺和", "chān huo"},
    {"cheng zhi", "称职", "chèn zhí"},
    {"chi pi sa", "吃比萨", "chī bǐ sà"},
    {"chui shou ke de", "唾手可得", "唾(tuò)手可得"},
    {"ci ya", "龇牙", "zī yá"},
    {"ci ya lie zui", "龇牙咧嘴", "zī yá liě zuǐ"},
    {"ci zhe ya", "龇着牙", "zī zhe yá"},
    {"cou huo", "凑活", "凑合(he)"},
    {"cu kuang", "粗犷", "粗犷(guǎng)"},
    {"cu zao", "粗糙", "粗糙(cāo)"},
    {"da fu bian bian", "大腹便便", "dà fù pián pián"},
    {"da jia lai zhao cha", "大家来找茬", "大家来找碴"},
    {"da jia lai zhao cha er", "大家来找茬儿", "大家来找碴儿"},
    {"da wan ma", "大宛马", "dà yuān mǎ"},
    {"dao hang", "道行", "dào heng"},
    {"dao shang", "捯饬", "捯饬(chì)"},
    {"dao zai shi ni", "道在屎溺", "道在屎溺(niào)"},
    {"du le le", "独乐乐", "dú yuè lè"},
    {"e fu", "饿殍", "饿殍(piǎo)"},
    {"fa xiao", "发酵", "fā jiào"},
    {"fa zhi", "阈值", "yù zhí"},
    {"feng chan", "封禅", "fēng shàn"},
    {"feng qi yu qing ping zhi mo", "风起于青𬞟之末", "风起于青𬞟(pín)之末"},
    {"fu gu zhi qu", "附骨之疽", "附骨之疽(jū)"},
    {"ga li", "蛤蜊", "蛤(gé)蜊"},
    {"ga ran er zhi", "戛然而止", "戛(jiá)然而止"},
    {"gang fu zi yong", "刚愎自用", "刚愎(bì)自用"},
    {"gao ju li", "高句丽", "高句(gōu)丽"},
    {"ge shou", "恪守", "恪(kè)守"},
    {"ge zhi wo", "胳肢窝", "胳(gā)肢窝"},
    {"gei yu", "给予", "jǐ yǔ"},
    {"geng quan", "梗犬", "㹴犬"},
    {"gong quan", "拱券", "gǒng xuàn"},
    {"gong shang jiao zhi yu", "宫商角徵羽", "宫商角(jué)徵羽"},
    {"gu xian", "股癣", "gǔ xuǎn"},
    {"gua gua zhui di", "呱呱坠地", "呱(gū)呱坠地"},
    {"guan ka", "关卡", "guān qiǎ"},
    {"gui bu", "跬步", "kuǐ bù"},
    {"gui ju", "诡谲", "诡谲(jué)"},
    {"gui lie", "龟裂", "jūn liè"},
    {"guo pu", "果脯", "guǒ fǔ"},
    {"hai shen wei", "海参崴", "hǎi shēn wǎi"},
    {"hao zhou", "亳州", "亳(bó)州"},
    {"hou pu", "厚朴", "hòu pò "},
    {"hua ban xian", "花斑癣", "huā bān xuǎn"},
    {"hun dun", "馄饨", "hún tun"},
    {"huo luo", "饸饹", "hé le"},
    {"jia ping ao", "贾平凹", "jiǎ píng wā"},
    {"jiao dou shi", "角斗士", "角(jué)斗士"},
    {"jiao se", "角色", "jué sè"},
    {"jiao xian", "脚癣", "jiǎo xuǎn"},
    {"jiao zhu", "角逐", "角(jué)逐"},
    {"jie pao", "解剖", "jiě pōu"},
    {"jie si di li", "歇斯底里", "xiē sī dǐ lǐ"},
    {"jie su", "结束", "结束(shù)"},
    {"jie zha", "结扎", "jié zā"},
    {"jin kui", "金匮", "金匮(guì)"},
    {"jing gao", "甑糕", "甑(zèng)糕"},
    {"ju hui", "钜惠", "巨惠"},
    {"ju mai cai", "苣荬菜", "qǔ mǎi cài"},
    {"ju tou", "噱头", "噱(xué)头"},
    {"ka bo zi", "卡脖子", "qiǎ bó zi"},
    {"li li", "李悝", "lǐ kuī"},
    {"li neng kang ding", "力能扛鼎", "lì néng gāng dǐng"},
    {"liu an shi", "六安市", "lù ān shì"},
    {"liu an xian", "六安县", "lù ān xiàn"},
    {"luo an suan", "酪氨酸", "酪(lào)氨酸"},
    {"luo shi fen", "螺蛳粉", "luó sī fěn"},
    {"mai yuan", "埋怨", "mán yuàn"},
    {"mei shi zi", "没食子", "没(mò)食子"},
    {"mi lu", "秘鲁", "秘(bì)鲁"},
    {"mian mian xiang xu", "面面相觑", "面面相觑(qù)"},
    {"miao lun", "谬论", "谬(miù)论"},
    {"mo ban", "模板", "mú bǎn"},
    {"mo ju", "模具", "mú jù"},
    {"mo ling liang ke", "模棱两可", "mó léng liǎng kě"},
    {"mo xie zuo", "魔蝎座", "摩羯(jié)座"},
    {"mo yang", "模样", "mú yàng"},
    {"mu na", "木讷", "mù nè"},
    {"na mo a mi tuo fo", "南无阿弥陀佛", "nā mó ē mí tuó fó"},
    {"nan jing liu he", "南京六合", "nán jīng lù hé"},
    {"nan jing shi liu he", "南京六合区", "nán jīng lù hé qū"},
    {"nan jing shi liu he qu", "南京市六合区", "nán jīng shì lù hé qū"},
    {"nan wu a mi tuo fo", "南无阿弥陀佛", "nā mó ē mí tuó fó"},
    {"nan wu e mi tuo fo", "南无阿弥陀佛", "nā mó ē mí tuó fó"},
    {"nao gu", "桡骨", "ráo gǔ"},
    {"nao zu zhong", "脑卒中", "nǎo cù zhòng"},
    {"nian tie", "粘贴", "粘(zhān)贴"},
    {"nian yi nian", "粘一粘", "粘(zhān)"},
    {"niu jing", "牛丼", "牛丼(dǎn)"},
    {"niu jing fan", "牛丼饭", "牛丼(dǎn)饭"},
    {"niu kou", "拗口", "拗(ào)口"},
    {"niu pi xian", "牛皮癣", "niú pí xuǎn"},
    {"nong tang", "弄堂", "lòng táng"},
    {"nuan he", "暖和", "nuǎn huo"},
    {"nuo da", "偌大", "偌(ruò)大"},
    {"pan yang hu", "鄱阳湖", "鄱(pó)阳湖"},
    {"pao fen", "剖分", "pōu fēn"},
    {"pao fu chan", "剖腹产", "剖(pōu)腹产"},
    {"pao gong chan", "剖宫产", "剖(pōu)宫产"},
    {"pi sa", "披萨", "比(bǐ)萨"},
    {"pi sa bing", "比萨饼", "bǐ sà bǐng"},
    {"pi yi", "裨益", "裨(bì)益"},
    {"po ji pao", "迫击炮", "迫(pǎi)击炮"},
    {"pu an suan", "脯氨酸", "脯(fǔ)氨酸"},
    {"pu gai", "扑街", "仆街"},
    {"pu gai zai", "扑街仔", "仆街仔"},
    {"pu jie", "扑街", "仆街"},
    {"pu jie zai", "扑街仔", "仆街仔"},
    {"pu ru", "哺乳", "bǔ rǔ"},
    {"qi ke fu", "契科夫", "契诃(hē)夫"},
    {"qi yu qing ping zhi mo", "起于青𬞟之末", "起于青𬞟(pín)之末"},
    {"qian ma zhen", "荨麻疹", "xún má zhěn"},
    {"qiang jin", "强劲", "qiáng jìng"},
    {"qing ping le", "清平乐", "清平乐(yuè)"},
    {"qing ping zhi mo", "青𬞟之末", "青𬞟(pín)之末"},
    {"qing zha", "倾轧", "倾轧(yà)"},
    {"ren chen", "妊娠", "妊娠(shēn)"},
    {"ren mo gou yang", "人模狗样", "rén mú gǒu yàng"},
    {"rou pu", "肉脯", "ròu fǔ"},
    {"rou yi", "柔荑", "róu tí"},
    {"rou yi hua xu", "柔荑花序", "柔荑(tí)花序"},
    {"san wei zhen huo", "三昧真火", "三昧(mèi)真火"},
    {"sha cao", "莎草", "suō cǎo"},
    {"sha di li", "刹帝利", "chà dì lì"},
    {"shan mu", "杉木", "shā mù"},
    {"shan qi da deng", "氙气大灯", "氙(xiān)气大灯"},
    {"shan qi deng", "氙气灯", "氙(xiān)气灯"},
    {"shan qi shou dian tong", "氙气手电筒", "氙(xiān)气手电筒"},
    {"shang feng die", "裳凤蝶", "裳(cháng)凤蝶"},
    {"shang jia", "商贾", "商贾(gǔ)"},
    {"shen tu", "神荼", "神荼(shū)"},
    {"shen tu yu lei", "神荼郁垒", "神荼(shū)郁垒(lǜ)"},
    {"shou ru rou yi", "手如柔荑", "手如柔荑(tí)"},
    {"shui fu", "说服", "shuō fú"},
    {"si ye", "肄业", "肄(yì)业"},
    {"suo sha mi", "缩砂密", "缩(sù)砂密"},
    {"ta sha xing", "踏莎行", "踏莎(suō)行"},
    {"tai xing shan", "太行山", "tài háng shān"},
    {"tang mu jie she", "瞠目结舌", "瞠(chēng)目结舌"},
    {"teng man", "藤蔓", "téng wàn"},
    {"ti an", "堤岸", "堤(dī)岸"},
    {"ti xian", "体癣", "tǐ xuǎn"},
    {"tiao huan", "调换", "diào huàn"},
    {"tong ti", "胴体", "dòng tǐ"},
    {"tong xia", "恫吓", "dòng hè"},
    {"tou pi xue", "头皮屑", "tóu pí xiè"},
    {"tu fan", "吐蕃", "吐蕃(bō)"},
    {"tu gu hun", "吐谷浑", "吐谷(yù)浑"},
    {"tuo ben", "拓本", "拓(tà)本"},
    {"wen bo", "榅桲", "wēn po"},
    {"wen ting jun", "温庭筠", "温庭筠(yún)"},
    {"xi yun", "吸吮", "吸吮(shǔn)"},
    {"xia chi", "挟持", "挟(xié)持"},
    {"xian mei", "谄媚", "谄(chǎn)媚"},
    {"xiang dao", "巷道", "巷(hàng)道"},
    {"xiao dui", "校对", "校(jiào)对"},
    {"xiao mu", "酵母", "jiào mǔ"},
    {"xiao mu jun", "酵母菌", "jiào mǔ jūn"},
    {"xiao zheng", "校正", "校(jiào)正"},
    {"xie hu", "潟湖", "xì hú"},
    {"xin guang ti pang", "心广体胖", "心广体胖(pán)"},
    {"xin kuan ti pang", "心宽体胖", "xīn kuān tǐ pán"},
    {"xin xin xue zi", "莘莘学子", "莘(shēn)莘学子"},
    {"xing su", "星宿", "星宿(xiù)"},
    {"xu yu wei she", "虚与委蛇", "xū yǔ wēi yí"},
    {"xue fo lan", "雪佛兰", "xuě fú lán"},
    {"xue mai pen zhang", "血脉喷张", "血脉贲(bēn)张 | 血脉偾(fèn)张"},
    {"xun ma", "荨麻", "qián má"},
    {"ya lv jiang", "鸭绿江", "yā lù jiāng"},
    {"yi bao shi han", "一曝十寒", "一曝(pù)十寒"},
    {"yi ji du ren", "以己度人", "以己度(duó)人"},
    {"yi mo yi yang", "一模一样", "yī mú yī yàng"},
    {"yi ye bian zhou", "一叶扁舟", "一叶扁(piān)舟"},
    {"yi yu cheng zhen", "一语成谶", "一语成谶(chèn)"},
    {"yin gai", "应该", "应(yīng)该"},
    {"yin hong", "殷红", "yān hóng"},
    {"yin jiu jie ke", "饮鸩解渴", "饮鸩(zhèn)解渴"},
    {"yin jiu zhi ke", "饮鸩止渴", "饮鸩(zhèn)止渴"},
    {"yin li", "阴霾", "阴霾(mái)"},
    {"ying pin", "赝品", "赝(yàn)品"},
    {"you hui juan", "优惠券", "优惠券(quàn)"},
    {"you mai cai", "油麦菜", "莜麦菜"},
    {"you mo you yang", "有模有样", "yǒu mú yǒu yàng"},
    {"you shuo", "游说", "游说(shuì)"},
    {"yu he", "潏河", "潏(jué)河"},
    {"yu lei", "郁垒", "郁垒(lǜ)"},
    {"yu lei shen tu", "郁垒神荼", "郁垒(lǜ)神荼(shū)"},
    {"yuan sui", "芫荽", "yán suī"},
    {"zhang bai zhi", "张柏芝", "zhāng bó zhī"},
    {"zhao cha", "找茬", "找碴"},
    {"zhao cha er", "找茬儿", "找碴儿"},
    {"zhao xiang", "着想", "着(zhuó)想"},
    {"zheng shang", "整饬", "整饬(chì)"},
    {"zhi re", "炽热", "炽(chì)热"},
    {"zhi sheng", "吱声", "zī shēng"},
    {"zhong le le", "众乐乐", "zhòng yuè lè"},
    {"zhu jiao", "主角", "zhǔ jué"},
    {"zhu you tang", "朱祐樘", "朱祐樘(chēng)"},
    {"zhuang mo zuo yang", "装模作样", "zhuāng mú zuò yàng"},
    {"zhui xin qi xie", "椎心泣血", "椎(chuí)心泣血"},
    {"zhui xin qi xue", "椎心泣血", "椎(chuí)心泣血"},
    {"zi yuan zi ai", "自怨自艾", "自怨自艾(yì)"},
    {"zong zong", "淙淙", "淙(cóng)淙"},
    {"zu xian", "足癣", "zú xuǎn"},
};
constexpr size_t kCorrectionsCount = sizeof(kCorrections) / sizeof(kCorrections[0]);

constexpr std::string_view kLeftBracket = "［";   // U+FF3B
constexpr std::string_view kRightBracket = "］";  // U+FF3D

class CorrectorFilter final : public pipeline::Filter {
public:
    explicit CorrectorFilter(std::string_view ns) : ns_(ns.empty() ? "corrector" : ns) {}
    const char * name() const override { return "corrector"; }

    void configure(pipeline::ToolHost & host) override {
        auto & cfg = host.session().config();
        keep_comment_ = cfg.get_bool("translator/keep_comments").value_or(false);
        auto delim = cfg.get_string("speller/delimiter");
        if (delim && !delim->empty() && (*delim)[0] != ' ') {
            delimiter_ = (*delim)[0];
        } else {
            delimiter_ = 0;
        }
        std::string style = cfg.get_string(ns_).value_or("{comment}");
        auto pos = style.find("{comment}");
        if (pos != std::string::npos) {
            has_placeholder_ = true;
            style_prefix_ = style.substr(0, pos);
            style_suffix_ = style.substr(pos + 9);
        } else {
            has_placeholder_ = false;
            style_prefix_ = std::move(style);
            style_suffix_.clear();
        }
    }

    void reset(const pipeline::InputView &) override {}

    void push(pipeline::Item && it, pipeline::Sink & out) override {
        const std::string & cmt = it.cand.comment;
        if (cmt.size() > kLeftBracket.size() + kRightBracket.size() &&
            cmt.compare(0, kLeftBracket.size(), kLeftBracket) == 0 &&
            cmt.compare(cmt.size() - kRightBracket.size(), kRightBracket.size(), kRightBracket) == 0) {
            std::string_view pinyin(cmt.data() + kLeftBracket.size(),
                                    cmt.size() - kLeftBracket.size() - kRightBracket.size());
            std::string_view lookup_key = pinyin;
            if (delimiter_ != 0 && pinyin.find(delimiter_) != std::string_view::npos) {
                buf_.assign(pinyin);
                for (char & ch : buf_) {
                    if (ch == delimiter_) ch = ' ';
                }
                lookup_key = buf_;
            }
            auto * begin = kCorrections;
            auto * end = kCorrections + kCorrectionsCount;
            auto * found = std::lower_bound(begin, end, lookup_key,
                                            [](const Entry & e, std::string_view k) { return e.key < k; });
            if (found != end && found->key == lookup_key && it.base_text() == found->text) {
                apply_style(found->comment, it.cand.comment);
            } else if (keep_comment_) {
                // pinyin 指向 it.cand.comment 内部，先拷进 buf_ 避免自覆盖
                buf_.assign(pinyin);
                apply_style(buf_, it.cand.comment);
            } else {
                it.cand.comment.clear();
            }
        }
        out.push(std::move(it));
    }

    void flush(pipeline::Sink &) override {}
    int cap() const override { return 0; }

private:
    void apply_style(std::string_view val, std::string & dst) const {
        if (!has_placeholder_) {
            dst = style_prefix_;
            return;
        }
        if (style_prefix_.empty() && style_suffix_.empty()) {
            dst.assign(val);
            return;
        }
        dst.clear();
        dst.reserve(style_prefix_.size() + val.size() + style_suffix_.size());
        dst += style_prefix_;
        dst += val;
        dst += style_suffix_;
    }

    std::string ns_;
    bool keep_comment_ = false;
    char delimiter_ = 0;
    bool has_placeholder_ = true;
    std::string style_prefix_;
    std::string style_suffix_;
    std::string buf_;
};

}  // namespace

std::unique_ptr<pipeline::Filter> make_corrector(std::string_view ns) {
    return std::make_unique<CorrectorFilter>(ns);
}

}  // namespace suzu::addons
