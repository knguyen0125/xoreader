"""Letters of the Indic scripts, real words and random ones, for the tests here."""
import re, unicodedata

NAMES = ["Devanagari", "Bengali", "Gurmukhi", "Gujarati", "Oriya", "Tamil", "Telugu", "Kannada", "Malayalam", "Sinhala",
         "Thai", "Lao", "Khmer", "Myanmar", "Hebrew", "Arabic"]
FAMILY = {"Arabic": ("Naskh", "Nastaliq")}  # words in the name of the font
FIRST = [0x900 + 0x80 * k for k in range(12)] + [0x1780, 0x1000, 0x591, 0x620]
SIZE = [0x80] * 13 + [0xA0, 0x64, 0xE0]
VIRAMA = [0x94D, 0x9CD, 0xA4D, 0xACD, 0xB4D, 0xBCD, 0xC4D, 0xCCD, 0xD4D, 0xDCA, 0xE3A, 0xEBC, 0x17D2, 0x1039, 0x5B0, 0x651]
# From the Universal Declaration of Human Rights, article 1.
TEXT = {
    "Devanagari": "सभी मनुष्यों को गौरव और अधिकारों के मामले में जन्मजात स्वतन्त्रता और समानता प्राप्त है। उन्हें बुद्धि और अन्तरात्मा की देन प्राप्त है और परस्पर उन्हें भाईचारे के भाव से बर्ताव करना चाहिए। क्षत्रिय ज्ञान श्रृंगार राष्ट्र कर्म द्ध्य ट्ट ङ्क क्‍ष क्‌ष र्‍य र्कि",
    "Bengali": "সমস্ত মানুষ স্বাধীনভাবে সমান মর্যাদা এবং অধিকার নিয়ে জন্মগ্রহণ করে। তাঁদের বিবেক এবং বুদ্ধি আছে র্য র‍্য ক্ষ জ্ঞ কো কৌ",
    "Gurmukhi": "ਸਾਰਾ ਮਨੁੱਖੀ ਪਰਿਵਾਰ ਆਪਣੀ ਮਹਿਮਾ ਸ਼ਾਨ ਅਤੇ ਹੱਕਾਂ ਦੇ ਪੱਖੋਂ ਜਨਮ ਤੋਂ ਹੀ ਆਜ਼ਾਦ ਹੈ ਪ੍ਰੇਮ ਸ੍ਵੈ",
    "Gujarati": "પ્રતિષ્ઠા અને અધિકારોની દૃષ્ટિએ સર્વ માનવો જન્મથી સ્વતંત્ર અને સમાન હોય છે ક્ષ જ્ઞ શ્રી",
    "Oriya": "ସମସ୍ତ ମନୁଷ୍ୟ ଜନ୍ମକାଳରୁ ସ୍ୱାଧୀନ ଏବଂ ମର୍ଯ୍ୟାଦା ଓ ଅଧିକାରରେ ସମାନ କ୍ଷ ଜ୍ଞ କୋ କୌ",
    "Tamil": "மனிதப் பிறிவியினர் சகலரும் சுதந்திரமாகவே பிறக்கின்றனர் அவர்கள் மதிப்பிலும் உரிமைகளிலும் சமமானவர்கள் க்ஷ ஸ்ரீ கொ கோ கௌ",
    "Telugu": "ప్రతిపత్తిస్వత్వముల విషయమున మానవులెల్లరును జన్మతః స్వతంత్రులును సమానులును నగుదురు క్ష స్త్రీ కై",
    "Kannada": "ಎಲ್ಲಾ ಮಾನವರೂ ಸ್ವತಂತ್ರರಾಗಿಯೇ ಜನಿಸಿದ್ದಾರೆ ಘನತೆ ಮತ್ತು ಹಕ್ಕುಗಳಲ್ಲಿ ಸಮಾನರಾಗಿದ್ದಾರೆ ಕ್ಷ ಸ್ತ್ರೀ ರ್ಕ ಕೋ",
    "Malayalam": "മനുഷ്യരെല്ലാവരും തുല്യാവകാശങ്ങളോടും അന്തസ്സോടും സ്വാതന്ത്ര്യത്തോടുംകൂടി ജനിച്ചിട്ടുള്ളവരാണ് ക്ഷ സ്ത്രീ കൊ കോ",
    "Thai": "มนุษย์ ทั้งหลาย เกิด มา มี อิสระ และ เสมอภาค กัน ใน เกียรติศักดิ์ และ สิทธิ ต่าง มี เหตุผล มโนธรรม ควร ปฏิบัติ ต่อ ด้วย เจตนารมณ์ แห่ง ภราดรภาพ น้ำ ที่นี่ ผู้ใหญ่ ปู่ ฟ้า ญู ฐู กฎุมพี ซ้ำๆ ฯลฯ",
    "Lao": "ມະນຸດ ທຸກ ຄົນ ເກີດ ມາ ມີ ກຽດສັກສີ ສິດທິ ເສລີພາບ ແລະ ຄວາມ ສະເໝີພາບ ເທົ່າທຽມກັນ ນ້ຳ ທີ່ ຫຼາຍ ໝູ່",
    "Khmer": "មនុស្ស ទាំងអស់ កើត មក មាន សេរីភាព និង ភាព ស្មើៗ គ្នា ក្នុង ផ្នែក សេចក្ដី ថ្លៃថ្នូរ និង សិទ្ធិ ស្ត្រី ក្រោយ ប្រកប ដោយ វិចារណញ្ញាណ ង្គ្រ ង្រ្គ កៅអី កោះ កំពុង",
    "Myanmar": "လူတိုင်းသည် တူညီ လွတ်လပ်သော ဂုဏ်သိက္ခာဖြင့် လည်းကောင်း တူညီ အခွင့်အရေးများဖြင့် မွေးဖွားလာသူများ ဖြစ်သည် ကြွေ အင်္ဂလိပ် ဘုရားသခင် စက္ကူ မြန်မာ",
    "Hebrew": "בְּרֵאשִׁית בָּרָא אֱלֹהִים אֵת הַשָּׁמַיִם וְאֵת הָאָרֶץ וְרוּחַ מְרַחֶפֶת עַל־פְּנֵי יְרוּשָׁלִַם צׇהֳרַיִם שִׂמְחָה מִצְוֺת כׇּל לַיְלָה אַלטער פֿון ייִדיש \ufb2a\ufb35\ufb4b שָֽׁמַיִם לֵ֥אמֹר",
    # Arabic, with vowels, Persian, Urdu, Sindhi and Uyghur letters
    "Arabic": "يولد جميع الناس أحرارا متساوين في الكرامة والحقوق الله لله لا لأ إلا الآن كلا بلآ شئ سؤال مسؤولة قرآن ٱلله رحمٰن كتـــاب بِسْمِ ٱللَّهِ ٱلرَّحْمَٰنِ ٱلرَّحِيمِ جَلَسَ البَحَّارُ العَجُوزُ قُرْبَ النَّافِذَةِ لِأَنَّ الضَّالِّينَ تمام افراد بشر آزاد به دنیا می‌آیند و حیثیت پنجره گفت‌وگو خانه‌ای هیچ‌کس نمی‌دانست ژاله چرا تمام انسان آزاد پیدا ہوئے ہیں بوڑھا کھڑکی ٹھیک ڈاک گئے وہ مہینہ چاہیے ۂ ۓ ڄڃ ڳڱ ڀار ئۇيغۇر ھەممە ئادەم",
    "Sinhala": "සියලු මනුෂ්‍යයෝ නිදහස්ව උපත ලබා ඇත ගරුත්වයෙන් හා අයිතිවාසිකම්වලින් සමාන වෙති ක්‍ෂ ශ්‍රී කෝ",
}


class Letters:
    def __init__(self, k):
        first = FIRST[k]
        cps = [c for c in range(first, first + SIZE[k]) if unicodedata.category(chr(c)) != "Cn"]
        if NAMES[k] == "Arabic":  # without digits, signs and stops, and with some letters of the supplements
            cps = [c for c in [*range(0x620, 0x700), *range(0x750, 0x780), *range(0x8A0, 0x8B8), *range(0x8D4, 0x900)]
                   if unicodedata.category(chr(c)) in ("Mn", "Lo") and unicodedata.bidirectional(chr(c)) in ("AL", "NSM") and c != 0x8E2]
        self.virama = chr(VIRAMA[k])
        self.signs = [chr(c) for c in cps if unicodedata.category(chr(c)) in ("Mn", "Mc") and chr(c) != self.virama]
        self.letters = [chr(c) for c in cps if unicodedata.category(chr(c)) == "Lo"]
        self.other = [chr(c) for c in cps if unicodedata.category(chr(c)) not in ("Mn", "Mc", "Lo") and c not in (0x964, 0x965)]
        self.words = [w for w in re.split(r"[\s।]+", TEXT[NAMES[k]]) if w]

    def syllable(self, R):
        s = R.choice(self.letters)
        while R.random() < 0.35:
            s += self.virama + (R.choice(["\u200d", "\u200c"]) if R.random() < 0.1 else "") + R.choice(self.letters)
        while R.random() < 0.45:
            s += R.choice(self.signs)
        return s

    def word(self, R):
        """A real word, a random one, or letters without any sense."""
        kind = R.random()
        if kind < 0.35:
            return R.choice(self.words)
        if kind < 0.85:
            return "".join(self.syllable(R) for _ in range(R.choice([1, 1, 2, 3, 4, 7])))
        pool = [self.virama, "\u200d", "\u200c", "\u25cc", *R.sample(self.signs, min(4, len(self.signs))), *R.sample(self.letters, 4), *(self.other[:3])]
        return R.choice(self.letters + self.signs + [self.virama]) + "".join(R.choice(pool) for _ in range(R.choice([1, 3, 8, 20])))
