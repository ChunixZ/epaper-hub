"""Built-in starter fonts (WQY MicroHei / LXGW WenKai / Noto Serif SC) & public-domain classics + bilingual books."""

import asyncio
from pathlib import Path
from typing import Any, Dict, List

import httpx

from backend.media.converters import build_epf_font, convert_book_bytes, list_books, list_fonts

BUILTIN_FONT_SPECS = [
    {
        "id": "wqy-microhei",
        "filename": "wqy-microhei-文泉驿黑体.ttc",
        "local": "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
        "url": "",
    },
    {
        "id": "lxgw-wenkai",
        "filename": "lxgw-wenkai-霞鹜文楷.ttf",
        "local": "",
        "url": "https://github.com/lxgw/LxgwWenKai-Lite/releases/download/v1.510/LXGWWenKaiLite-Regular.ttf",
    },
    {
        "id": "noto-serif",
        "filename": "noto-serif-思源宋体.ttf",
        "local": "",
        "url": "https://github.com/google/fonts/raw/main/ofl/notoserifsc/NotoSerifSC%5Bwght%5D.ttf",
    },
    {
        "id": "noto-sans",
        "filename": "noto-sans-思源黑体.ttf",
        "local": "",
        "url": "https://github.com/google/fonts/raw/main/ofl/notosanssc/NotoSansSC%5Bwght%5D.ttf",
    },
    {
        "id": "lxgw-neoxihei",
        "filename": "lxgw-neoxihei-霞鹜新晰黑.ttf",
        "local": "",
        "url": "https://github.com/lxgw/LxgwNeoXiHei/releases/download/v1.224/LXGWNeoXiHei.ttf",
    },
    {
        "id": "zcool-xiaowei",
        "filename": "zcool-xiaowei-站酷小薇体.ttf",
        "local": "",
        "url": "https://github.com/google/fonts/raw/main/ofl/zcoolxiaowei/ZCOOLXiaoWei-Regular.ttf",
    },
    {
        "id": "zcool-huangyou",
        "filename": "zcool-huangyou-站酷黄油圆体.ttf",
        "local": "",
        "url": "https://github.com/google/fonts/raw/main/ofl/zcoolqingkehuangyou/ZCOOLQingKeHuangYou-Regular.ttf",
    },
    {
        "id": "zpix-pixel",
        "filename": "zpix-pixel-最像素点阵体.ttf",
        "local": "",
        "url": "https://github.com/SolidZORO/zpix-pixel-font/releases/download/v3.1.9/zpix.ttf",
    },
]

# Curated bilingual & classic public-domain texts (crisp short chapters ideal for 1.54" 200x200 e-paper!)
BILINGUAL_CLASSICS: List[Dict[str, str]] = [
    {
        "filename": "道德经-中英双语精选.txt",
        "content": """道德经（中英双语精选 · Tao Te Ching）
老子 / Laozi

第一章 道可道
道可道，非常道；名可名，非常名。
The Tao that can be told is not the eternal Tao.
The name that can be named is not the eternal Name.

无名天地之始，有名万物之母。
The nameless is the origin of Heaven and Earth; the named is the mother of all things.

故常无，欲以观其妙；常有，欲以观其徼。
Therefore let there always be non-being, so we may see their subtlety; and let there always be being, so we may see their outcome.

第八章 上善若水
上善若水。水善利万物而不争，处众人之所恶，故几于道。
The highest goodness is like water. Water benefits all things and does not compete. It dwells in the lowly places that all disdain, and so is close to the Tao.

居善地，心善渊，与善仁，言善信，政善治，事善能，动善时。夫唯不争，故无尤。
In dwelling, live close to the ground. In thinking, keep to the simple. In conflict, be fair and generous. Because it does not contend, it is free from blame.

第三十三章 知人者智
知人者智，自知者明。胜人者有力，自胜者强。
Knowing others is intelligence; knowing yourself is true wisdom. Mastering others is strength; mastering yourself is true power.

知足者富，强行者有志。不失其所者久，死而不亡者寿。
He who knows he has enough is rich. Perseverance is a sign of willpower.

第六十四章 千里之行
合抱之木，生于毫末；九层之台，起于累土；千里之行，始于足下。
A tree that fills a man's embrace grows from a tiny sprout. A nine-story tower begins with a heap of earth. A journey of a thousand miles begins with a single step.

第八十一章 信言不美
信言不美，美言不信。善者不辩，辩者不善。知者不博，博者不知。
Truthful words are not beautiful; beautiful words are not truthful. Good men do not argue; those who argue are not good.

圣人不积，既以为人己愈有，既以与人己愈多。
The sage does not hoard. The more he helps others, the more he benefits himself; the more he gives to others, the more he gets himself.
""",
    },
    {
        "filename": "伊索寓言-中英双语.txt",
        "content": """伊索寓言（中英双语 · Aesop's Fables）

第一章 龟兔赛跑 · The Tortoise and the Hare
A Hare was making fun of the Tortoise one day for being so slow.
一天，野兔嘲笑乌龟走得太慢了。

"Do you ever get anywhere?" he asked with a mocking laugh.
“你什么时候才能走到终点呀？”野兔讥笑着问。

"Yes," replied the Tortoise, "and I get there sooner than you think. I'll run you a race and prove it."
“能到，”乌龟回答，“而且比你想象的更快。我跟你赛跑证明给你看。”

The Hare was soon far out of sight, and to make the Tortoise feel how foolish it was to try a race with a Hare, he lay down beside the course to take a nap.
野兔很快跑得无影无踪，为了羞辱乌龟，他在路边躺下打起了盹。

The Tortoise meanwhile kept going slowly but steadily, and passed the place where the Hare was sleeping. When the Hare woke up, the Tortoise was near the goal.
乌龟一直缓慢而坚定地前进，超过了熟睡的野兔。等野兔醒来时，乌龟已经接近终点了。

Moral: Slow and steady wins the race.
寓意：稳扎稳打，坚持不懈终会赢得胜利。

第二章 狐狸与葡萄 · The Fox and the Grapes
A hungry Fox saw some fine bunches of grapes hanging from a vine that was trained along a high trellis.
一只饥饿的狐狸看到高架的葡萄藤上挂着几串饱满的葡萄。

He did his best to reach them by jumping as high as he could into the air. But it was all in vain, for they were just out of reach.
他拼命往高处跳，想够到葡萄，但一切都是徒劳，葡萄始终差一点够不着。

So he gave up trying, and walked away with an air of dignity and unconcern, remarking, "I thought those grapes were ripe, but I see now they are quite sour."
于是他放弃了，装出一副高傲不在乎的样子走开，嘴里嘟囔着：“我原以为那些葡萄熟了，现在看来其实酸得很。”

Moral: It is easy to despise what you cannot get.
寓意：人们很容易贬低自己得不到的东西。

第三章 北风与太阳 · The North Wind and the Sun
The North Wind and the Sun disputed as to which was the most powerful, and agreed that he should be declared the victor who could first strip a wayfaring man of his clothes.
北风和太阳争论谁更有力量，他们约定：谁能先让路上的行人脱掉外套，谁就是胜者。

The North Wind first tried his power and blew with all his might, but the keener his blasts, the closer the Traveler wrapped his cloak around him.
北风先发威，拼命猛吹，可风越刺骨，行人反而把斗篷裹得越紧。

Then the Sun shone out with all his warmth. The Traveler no sooner felt his genial rays than he took off one garment after another, and at last threw off his cloak.
接着太阳散发出温暖的光芒。行人感受到和煦的阳光，很快一件件脱掉衣服，最后把斗篷也脱了下来。

Moral: Persuasion is better than force.
寓意：温和的劝说胜过强硬的武力。

第四章 乌鸦喝水 · The Crow and the Pitcher
A Crow, half-dead with thirst, came upon a Pitcher which had once been full of water; but when the Crow put its beak into the mouth of the Pitcher he found that only very little water was left in it.
一只渴得半死的乌鸦发现一个水罐，可把嘴伸进去才发现里面只剩一点点水，怎么也够不着。

Then a thought came to him, and he took a pebble and dropped it into the Pitcher. Then he took another pebble and dropped it into the Pitcher.
这时他灵机一动，衔起一颗小石子丢进水罐，又衔起一颗丢进去。

At last he saw the water mount up near him, and after casting in a few more pebbles he was able to quench his thirst and save his life.
终于水位升到了瓶口附近，他又投了几颗石子，痛快地喝到了水，救了自己一命。

Moral: Little by little does the trick.
寓意：点滴积累，终能成事。
""",
    },
    {
        "filename": "培根随笔-论读书等-中英双语.txt",
        "content": """培根随笔精选（中英双语 · Essays of Francis Bacon）

第一章 论读书 · Of Studies
Studies serve for delight, for ornament, and for ability.
读书足以怡情，足以傅彩，足以长才。

Their chief use for delight, is in privateness and retiring; for ornament, is in discourse; and for ability, is in the judgment, and disposition of business.
其怡情也，最见于独处幽居之时；其傅彩也，最见于高谈阔论之中；其长才也，最见于处世判事之际。

Crafty men contemn studies, simple men admire them, and wise men use them; for they teach not their own use; but that is a wisdom without them, and above them, won by observation.
狡黠者鄙读书，无知者羡读书，唯明智之士用读书，然书并不以用处告人，用书之智不在书中，而在书外，全凭观察得之。

Read not to contradict and confute; nor to believe and take for granted; nor to find talk and discourse; but to weigh and consider.
读书时不可存心诘难作者，不可尽信书上所言，亦不可只为寻章摘句，而应推敲细思。

Some books are to be tasted, others to be swallowed, and some few to be chewed and digested.
书有可浅尝者，有可吞食者，少数则须咀嚼消化。

Reading maketh a full man; conference a ready man; and writing an exact man.
读书使人充实，讨论使人机智，笔记使人准确。

Histories make men wise; poets witty; the mathematics subtle; natural philosophy deep; moral grave; logic and rhetoric able to contend.
读史使人明智，读诗使人灵秀，数学使人周密，科学使人深刻，伦理学使人庄重，逻辑修辞之学使人善辩。

第二章 论真理 · Of Truth
"What is truth?" said jesting Pilate, and would not stay for an answer.
“何谓真理？”戏谑的彼拉多问道，却不等回答便转身离去。

Truth may perhaps come to the price of a pearl, that showeth best by day; but it will not rise to the price of a diamond or carbuncle, that showeth best in varied lights.
真理或许如珍珠，在白昼下最显光华；却不像钻石，能在变幻的灯光下折射虚幻的炫彩。

No pleasure is comparable to the standing upon the vantage-ground of truth.
没有什么愉悦能比得上立于真理的高地俯瞰世事。

Certainly, it is heaven upon earth, to have a man's mind move in charity, rest in providence, and turn upon the poles of truth.
倘若一个人心怀仁爱、顺应天道、以真理为轴心而行，那便是人间的天堂。
""",
    },
    {
        "filename": "孙子兵法-精选篇.txt",
        "content": """孙子兵法（精选篇）
孙武

第一篇 始计篇
孙子曰：兵者，国之大事，死生之地，存亡之道，不可不察也。
故经之以五事，校之以计，而索其情：一曰道，二曰天，三曰地，四曰将，五曰法。
道者，令民与上同意也，故可以与之死，可以与之生，而不畏危。
天者，阴阳、寒暑、时制也。地者，远近、险易、广狭、死生也。
将者，智、信、仁、勇、严也。法者，曲制、官道、主用也。
夫未战而庙算胜者，得算多也；未战而庙算不胜者，得算少也。多算胜，少算不胜，而况于无算乎！

第三篇 谋攻篇
孙子曰：凡用兵之法，全国为上，破国次之；全军为上，破军次之。
是故百战百胜，非善之善者也；不战而屈人之兵，善之善者也。
故上兵伐谋，其次伐交，其次伐兵，其下攻城。
故曰：知彼知己，百战不殆；不知彼而知己，一胜一负；不知彼，不知己，每战必殆。

第四篇 军形篇
孙子曰：昔之善战者，先为不可胜，以待敌之可胜。不可胜在己，可胜在敌。
故善战者，能为不可胜，不能使敌之必可胜。故曰：胜可知，而不可为。
胜兵先胜而后求战，败兵先战而后求胜。

第五篇 兵势篇
凡战者，以正合，以奇胜。故善出奇者，无穷如天地，不竭如江河。
故善战者，求之于势，不责于人，故能择人而任势。

第七篇 军争篇
故其疾如风，其徐如林，侵掠如火，不动如山，难知如阴，动如雷震。
""",
    },
    {
        "filename": "小王子-中英双语精选.txt",
        "content": """小王子（中英双语精选 · The Little Prince）

第一章 驯服与狐狸 · The Fox
"What does that mean — 'tame'?"
“‘驯服’是什么意思？”小王子问。

"It is an act too often neglected," said the fox. "It means to establish ties."
“这是早已被遗忘的事情，”狐狸说，“它的意思是‘建立羁绊’。”

"To me, you are still nothing more than a little boy who is just like a hundred thousand other little boys. And I have no need of you."
“对我来说，你现在只是一个小男孩，就像成千上万个其他小男孩一样。我不需要你。”

"But if you tame me, then we shall need each other. To me, you will be unique in all the world. To you, I shall be unique in all the world."
“但如果你驯服了我，我们就会彼此需要。对我来说，你就是世界上独一无二的；对你来说，我也是世界上独一无二的。”

第二章 狐狸的秘密 · The Secret
"Goodbye," said the fox. "And now here is my secret, a very simple secret:"
“再见，”狐狸说，“这是我的秘密，一个非常简单的秘密：”

"It is only with the heart that one can see rightly; what is essential is invisible to the eye."
“只有用心才能看清。本质的东西用眼睛是看不见的。”

"It is the time you have wasted for your rose that makes your rose so important."
“正是你为你的玫瑰花费的时间，才使你的玫瑰变得如此重要。”

"You become responsible, forever, for what you have tamed. You are responsible for your rose."
“你要永远为你所驯服的东西负责。你要对你的玫瑰负责。”

第三章 沙漠与水井 · The Well
"What makes the desert beautiful," said the little prince, "is that somewhere it hides a well."
“沙漠之所以美丽，”小王子说，“是因为在它的某个角落里藏着一口井。”

"The stars are beautiful, because of a flower that cannot be seen."
“星星之所以美丽，是因为有一朵看不见的花。”

"All grown-ups were once children — although few of them remember it."
“所有大人都曾经是孩子，只是很少有人记得罢了。”
""",
    },
]

REMOTE_GUTENBERG_BOOKS = [
    # Chinese Four Great Classical Novels (auto converted Traditional -> Simplified Chinese!)
    {"filename": "xiyouji-西游记-四大名著.txt",          "url": "https://www.gutenberg.org/cache/epub/23962/pg23962.txt", "to_sc": True},
    {"filename": "sanguoyanyi-三国演义-四大名著.txt",     "url": "https://www.gutenberg.org/cache/epub/23950/pg23950.txt", "to_sc": True},
    {"filename": "shuihuzhuan-水浒传-四大名著.txt",       "url": "https://www.gutenberg.org/cache/epub/23863/pg23863.txt", "to_sc": True},
    {"filename": "hongloumeng-红楼梦-四大名著.txt",       "url": "https://www.gutenberg.org/cache/epub/24264/pg24264.txt", "to_sc": True},
    # Classic Chinese Literature
    {"filename": "tangshi300-唐诗三百首.txt",            "url": "https://www.gutenberg.org/cache/epub/52323/pg52323.txt", "to_sc": True},
    {"filename": "nahan-呐喊-鲁迅.txt",                  "url": "https://www.gutenberg.org/cache/epub/27166/pg27166.txt", "to_sc": True},
    # English Public-Domain Bestseller Classics
    {"filename": "sherlock-福尔摩斯探案集-英文原著.txt",   "url": "https://www.gutenberg.org/cache/epub/1661/pg1661.txt",   "to_sc": False},
    {"filename": "gatsby-了不起的盖茨比-英文原著.txt",     "url": "https://www.gutenberg.org/cache/epub/64317/pg64317.txt", "to_sc": False},
    {"filename": "pride-傲慢与偏见-英文原著.txt",          "url": "https://www.gutenberg.org/cache/epub/1342/pg1342.txt",   "to_sc": False},
    {"filename": "walden-瓦尔登湖-英文原著.txt",           "url": "https://www.gutenberg.org/cache/epub/205/pg205.txt",     "to_sc": False},
    {"filename": "alice-爱丽丝梦游仙境-英文原著.txt",      "url": "https://www.gutenberg.org/cache/epub/11/pg11.txt",       "to_sc": False},
]


async def install_starter_fonts(store) -> Dict[str, Any]:
    """Install & build 16/20/24px .epf bitmaps for WQY MicroHei, LXGW WenKai, and Noto Serif SC."""
    existing = {f["id"] for f in list_fonts(store)}
    installed = []
    errors = []
    async with httpx.AsyncClient(timeout=45.0, follow_redirects=True) as client:
        for spec in BUILTIN_FONT_SPECS:
            # Skip if already built (match full spec id prefix, e.g. 'noto-sans' != 'noto-serif')
            slug_match = any(eid.startswith(spec["id"]) for eid in existing)
            if slug_match:
                installed.append({"name": spec["filename"], "status": "already_exists"})
                continue
            try:
                if spec["local"] and Path(spec["local"]).exists():
                    raw = Path(spec["local"]).read_bytes()
                elif spec["url"]:
                    r = await client.get(spec["url"])
                    r.raise_for_status()
                    raw = r.content
                else:
                    continue
                meta = await asyncio.to_thread(build_epf_font, store, spec["filename"], raw, (16, 20, 24))
                installed.append({"name": meta["name"], "id": meta["id"], "status": "built"})
            except Exception as exc:
                errors.append({"name": spec["filename"], "error": str(exc)[:120]})
    return {"ok": True, "installed": installed, "errors": errors, "total_fonts": len(list_fonts(store))}


async def install_starter_books(store) -> Dict[str, Any]:
    """Install curated Chinese classics, bilingual English-Chinese books, and Gutenberg English classic."""
    installed = []
    errors = []
    for item in BILINGUAL_CLASSICS:
        meta = await asyncio.to_thread(convert_book_bytes, store, item["filename"], item["content"].encode("utf-8"))
        installed.append({"title": meta["title"], "size": meta["size_bytes"]})

    async with httpx.AsyncClient(timeout=45.0, follow_redirects=True) as client:
        for rb in REMOTE_GUTENBERG_BOOKS:
            try:
                r = await client.get(rb["url"])
                r.raise_for_status()
                text = r.text
                # Strip Project Gutenberg boilerplate header/footer cleanly
                start_marker = "*** START OF THE PROJECT GUTENBERG"
                end_marker = "*** END OF THE PROJECT GUTENBERG"
                sidx = text.find(start_marker)
                if sidx >= 0:
                    nl = text.find("\n", sidx)
                    if nl >= 0:
                        text = text[nl + 1:]
                eidx = text.find(end_marker)
                if eidx >= 0:
                    text = text[:eidx]
                if rb.get("to_sc"):
                    try:
                        import zhconv
                        text = zhconv.convert(text, "zh-cn")
                    except Exception:
                        pass
                meta = await asyncio.to_thread(convert_book_bytes, store, rb["filename"], text.strip().encode("utf-8"))
                installed.append({"title": meta["title"], "size": meta["size_bytes"]})
            except Exception as exc:
                errors.append({"title": rb["filename"], "error": str(exc)[:120]})
    return {"ok": True, "installed": installed, "errors": errors, "total_books": len(list_books(store))}
