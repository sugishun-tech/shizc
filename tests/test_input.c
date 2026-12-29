/* SPDX-License-Identifier: BSD-3-Clause */
#include "shizc.h"
#include "shizc_input.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void roman(const char *from,const char *to,int finalize) {
    char output[SHIZC_MAX_OUTPUT];
    int n=shizc_romaji(from,output,sizeof(output),finalize);
    if(n<0 || strcmp(output,to)) {
        fprintf(stderr,"romaji test mismatch: %s -> %s, expected %s\n",from,n<0?"ERROR":output,to);
        assert(0);
    }
    assert((size_t)n==strlen(to));
}
static uint32_t random_state=0xa19fbb02u;
static uint32_t random32(void) {
    random_state^=random_state<<13;random_state^=random_state>>17;random_state^=random_state<<5;
    return random_state;
}
int main(void) {
    roman("","",0);roman("aiueo","あいうえお",0);
    roman("kon'nichiha","こんにちは",0);
    roman("Konnnichiha","こんにちは",0);
    roman("konnichiha","こんいちは",0);
    roman("gakkou","がっこう",1);
    roman("matcha","まっちゃ",1);
    roman("shin'ya","しんや",1);
    roman("kin'youbi","きんようび",1);
    roman("kan'i","かんい",1);
    roman("kan","かn",0);roman("kan","かん",1);
    roman("nn","ん",0);roman("nna","んあ",0);
    roman("onnna","おんな",1);roman("nnni","んに",1);
    roman("n","n",0);roman("n","ん",1);
    roman("nnn","んn",0);roman("nnn","んん",1);
    roman("nnnn","んん",0);roman("nnnnn","んんn",0);
    roman("nnnnn","んんん",1);roman("nnnnnn","んんん",0);
    roman("naninuneno","なにぬねの",0);
    roman("nnanninunnennon","んあんいぬんえんおn",0);
    roman("nnannninnnunnnennno","んあんにんぬんねんの",1);
    roman("nna nni nnu nne nno","んあ んい んう んえ んお",1);
    roman("nnna nnni nnnu nnne nnno","んな んに んぬ んね んの",1);
    roman("nya nyu nyo nyi nye","にゃ にゅ にょ にぃ にぇ",0);
    roman("nnya nnyu nnyo","んや んゆ んよ",0);
    roman("nnnya nnnyu nnnyo","んにゃ んにゅ んにょ",0);
    roman("n'na n'ni n'nu n'ne n'no","んな んに んぬ んね んの",0);
    roman("n'nya n'nyu n'nyo","んにゃ んにゅ んにょ",0);
    roman("nynya","nyにゃ",0);roman("nyka","nyか",1);
    roman("xnnaxnnyaxnn","んなんにゃんん",1);
    roman("nnanna","んあんあ",0);roman("nnnanna","んなんあ",0);
    roman("NNNya","んにゃ",0);
    roman("n日本語nあ","ん日本語んあ",0);
    /* Mozc's default table intentionally reserves ww until the next key. */
    roman("ww","ww",0);roman("ww","っ",1);
    roman("www","www",0);roman("www","www",1);
    roman("wwww","wwww",0);roman("wwww","wwww",1);
    roman("wwwe","wっうぇ",0);roman("wwe","っうぇ",1);
    roman("ny","ny",0);roman("nya","にゃ",0);
    roman("n!","ん!",0);roman("n'","ん",0);
    roman("k","k",0);roman("kk","っk",0);
    roman("xtsu","っ",1);roman("ltsu","っ",1);
    roman("fa-fi-fe-fo","ふぁーふぃーふぇーふぉ",1);
    roman("va,vi,vu,ve,vo.","ゔぁ、ゔぃ、ゔ、ゔぇ、ゔぉ。",1);
    roman("[nihongo]","「にほんご」",1);
    roman("python3","pyてょん3",1);
    roman("abc日本語","あbc日本語",1);
    roman("ひらがな,katakana.","ひらがな、かたかな。",1);
    char output[SHIZC_MAX_OUTPUT];
    assert(shizc_katakana("がっこう、ぱん。ゔぁー",output,sizeof(output),0)>=0);
    assert(!strcmp(output,"ガッコウ、パン。ヴァー"));
    assert(shizc_katakana("がっこう、ぱん。ゔぁー",output,sizeof(output),1)>=0);
    assert(!strcmp(output,"ｶﾞｯｺｳ､ﾊﾟﾝ｡ｳﾞｧｰ"));
    assert(shizc_katakana("アイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワヲン",output,sizeof(output),1)>=0);
    assert(!strcmp(output,"ｱｲｳｴｵｶｷｸｹｺｻｼｽｾｿﾀﾁﾂﾃﾄﾅﾆﾇﾈﾉﾊﾋﾌﾍﾎﾏﾐﾑﾒﾓﾔﾕﾖﾗﾘﾙﾚﾛﾜｦﾝ"));
    assert(shizc_katakana("ガギグゲゴザジズゼゾダヂヅデドバビブベボパピプペポ",output,sizeof(output),1)>=0);
    assert(!strcmp(output,"ｶﾞｷﾞｸﾞｹﾞｺﾞｻﾞｼﾞｽﾞｾﾞｿﾞﾀﾞﾁﾞﾂﾞﾃﾞﾄﾞﾊﾞﾋﾞﾌﾞﾍﾞﾎﾞﾊﾟﾋﾟﾌﾟﾍﾟﾎﾟ"));
    assert(shizc_katakana("ヷヸヹヺＡＢＣ１２３！　",output,sizeof(output),1)>=0);
    assert(!strcmp(output,"ﾜﾞｲﾞｴﾞｦﾞABC123! "));
    assert(shizc_hiragana("カタカナ・ヴァ",output,sizeof(output))>=0);
    assert(!strcmp(output,"かたかな・ゔぁ"));
    assert(shizc_latin("ABC-123 xyz!",output,sizeof(output),0)>=0);
    assert(!strcmp(output,"ABC-123 xyz!"));
    assert(shizc_latin("ABC-123 xyz!",output,sizeof(output),1)>=0);
    assert(!strcmp(output,"ＡＢＣ－１２３　ｘｙｚ！"));
    assert(shizc_latin("ＡＢＣ－１２３　ｘｙｚ！",output,sizeof(output),0)>=0);
    assert(!strcmp(output,"ABC-123 xyz!"));
    assert(shizc_latin("きょう",output,sizeof(output),0)>=0);
    assert(!strcmp(output,"kyou"));
    assert(shizc_latin("ヵヶゕゖ",output,sizeof(output),0)>=0);
    assert(!strcmp(output,"xkaxkexkaxke"));
    /* Only explicit script/width conversion normalizes direct kana keys. */
    for(int final=0;final<2;++final) {
        assert(shizc_japanese("ｶﾞか\u3099",output,sizeof(output),final)==12);
        assert(!strcmp(output,"ｶﾞか\u3099"));
    }
    assert(shizc_hiragana("ｶﾞ",output,sizeof(output))==3 && !strcmp(output,"が"));
    assert(shizc_hiragana("わ\u3099ヸヹヺ",output,sizeof(output))==24);
    assert(!strcmp(output,"わ\u3099ゐ\u3099ゑ\u3099を\u3099"));
    assert(shizc_katakana(output,output,sizeof(output),0)==12 && !strcmp(output,"ヷヸヹヺ"));
    assert(shizc_latin(output,output,sizeof(output),0)==12 && !strcmp(output,"ヷヸヹヺ"));
    assert(shizc_hiragana("｢ｶﾞｯｺｳ､ﾊﾟﾝ｡｣",output,sizeof(output))>=0);
    assert(!strcmp(output,"「がっこう、ぱん。」"));
    assert(shizc_katakana("ｶﾞｯｺｳ･ﾊﾟﾝ･ｳﾞｧｰ",output,sizeof(output),0)>=0);
    assert(!strcmp(output,"ガッコウ・パン・ヴァー"));
    assert(shizc_latin("ｶﾞｯｺｳき\u3099んこうハ\u309aン",output,sizeof(output),0)>=0);
    assert(!strcmp(output,"gakkouginkoupan"));
    assert(shizc_latin("ｳﾞｧ¥",output,sizeof(output),1)>=0 && !strcmp(output,"ｖａ￥"));
    assert(shizc_latin("￥",output,sizeof(output),0)==2 && !strcmp(output,"¥"));
    assert(shizc_katakana("￥",output,sizeof(output),1)==2 && !strcmp(output,"¥"));
    assert(shizc_hiragana("ｱﾞｶﾟﾊﾟﾞ",output,sizeof(output))>=0);
    assert(!strcmp(output,"あ\u3099か\u309aぱ\u3099"));
    static const char half[]="｡｢｣､･ｦｧｨｩｪｫｬｭｮｯｰｱｲｳｴｵｶｷｸｹｺｻｼｽｾｿﾀﾁﾂﾃﾄﾅﾆﾇﾈﾉﾊﾋﾌﾍﾎﾏﾐﾑﾒﾓﾔﾕﾖﾗﾘﾙﾚﾛﾜﾝﾞﾟ";
    static const char wide[]="。「」、・ヲァィゥェォャュョッーアイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワン\u3099\u309a";
    assert(shizc_katakana(half,output,sizeof(wide),0)>=0 && !strcmp(output,wide));
    assert(shizc_katakana(output,output,sizeof(half),1)>=0 && !strcmp(output,half));
    assert(shizc_utf8_valid("日本語",9));
    assert(shizc_utf8_valid("\xf0\x9f\x98\x80",4));
    static const struct {unsigned char bytes[5];size_t length;} bad[]={
        {{0xc0,0xaf},2},{{0xc1,0xbf},2},{{0xe0,0x80,0xaf},3},{{0xed,0xa0,0x80},3},
        {{0xf0,0x80,0x80,0xaf},4},{{0xf4,0x90,0x80,0x80},4},{{0xf5,0x80,0x80,0x80},4},
        {{0xff},1},{{0x80},1},{{0xe3,0x81},2},{{0xc2},1},{{0xe3,'A',0x82},3}
    };
    for(size_t i=0;i<sizeof(bad)/sizeof(bad[0]);++i) {
        assert(!shizc_utf8_valid((const char*)bad[i].bytes,bad[i].length));
        assert(shizc_romaji((const char*)bad[i].bytes,output,sizeof(output),1)<0);
        assert(shizc_katakana((const char*)bad[i].bytes,output,sizeof(output),1)<0);
        assert(shizc_hiragana((const char*)bad[i].bytes,output,sizeof(output))<0);
        assert(shizc_japanese((const char*)bad[i].bytes,output,sizeof(output),1)<0);
        assert(shizc_latin((const char*)bad[i].bytes,output,sizeof(output),0)<0);
    }
    char tiny[4]="OLD";
    assert(shizc_romaji("ka",tiny,3,1)<0 && !strcmp(tiny,"OLD"));
    assert(shizc_romaji("ka",tiny,4,1)==3 && !strcmp(tiny,"か"));
    strcpy(tiny,"OLD");
    assert(shizc_katakana("ガ",tiny,4,1)<0 && !strcmp(tiny,"OLD"));
    assert(shizc_hiragana("ヷ",tiny,sizeof(tiny))<0 && !strcmp(tiny,"OLD"));
    assert(shizc_hiragana("ｶﾞ",tiny,sizeof(tiny))==3 && !strcmp(tiny,"が"));
    assert(shizc_romaji("a",output,0,1)<0);
    assert(shizc_romaji(NULL,output,sizeof(output),1)<0);
    assert(shizc_katakana(NULL,output,sizeof(output),1)<0);
    char limit[SHIZC_MAX_INPUT+1];memset(limit,'a',sizeof(limit));limit[sizeof(limit)-1]=0;
    assert(shizc_romaji(limit,output,sizeof(output),1)<0);
    limit[SHIZC_MAX_INPUT-1]=0;
    assert(shizc_romaji(limit,output,sizeof(output),1)==(SHIZC_MAX_INPUT-1)*3);
    char in_place[64]="kon'nichiha";
    assert(shizc_romaji(in_place,in_place,sizeof(in_place),1)>=0 && !strcmp(in_place,"こんにちは"));
    assert(shizc_katakana(in_place,in_place,sizeof(in_place),0)>=0 && !strcmp(in_place,"コンニチハ"));
    /* Independent invariant checks for random malformed UTF-8 and short buffers. */
    for(unsigned trial=0;trial<50000;++trial) {
        char raw[65];size_t n=random32()%64;
        for(size_t i=0;i<n;++i) raw[i]=(char)(1+random32()%255);
        raw[n]=0;
        struct {char buffer[256];unsigned char guard[16];} guarded;
        size_t capacity=1+random32()%256;
        for(unsigned transform=0;transform<5;++transform) {
            memset(&guarded,0xa5,sizeof(guarded));
            int result;
            if(transform==0) result=shizc_romaji(raw,guarded.buffer,capacity,(int)(trial&1u));
            else if(transform==1) result=shizc_katakana(raw,guarded.buffer,capacity,(int)(trial&1u));
            else if(transform==2) result=shizc_hiragana(raw,guarded.buffer,capacity);
            else if(transform==3) result=shizc_latin(raw,guarded.buffer,capacity,(int)(trial&1u));
            else result=shizc_japanese(raw,guarded.buffer,capacity,(int)(trial&1u));
            if(result>=0) {
                assert(shizc_utf8_valid(raw,n));assert((size_t)result<capacity);
                assert(guarded.buffer[result]==0);assert(shizc_utf8_valid(guarded.buffer,(size_t)result));
            } else {
                for(size_t k=0;k<sizeof(guarded.buffer);++k)
                    assert((unsigned char)guarded.buffer[k]==0xa5);
            }
            for(size_t k=capacity;k<sizeof(guarded.buffer);++k)
                assert((unsigned char)guarded.buffer[k]==0xa5);
            for(size_t k=0;k<sizeof(guarded.guard);++k) assert(guarded.guard[k]==0xa5);
        }
    }
    puts("input: romaji, kana/Latin widths, UTF-8 rejection, boundaries, 250000 transform fuzz cases passed");
    return 0;
}
