#pragma once

#include <stdint.h>

// 同时在缸里的鱼数量上限，网页和鱼缸共用。
constexpr uint8_t AquariumMaxFish = 6;
// 底部场景数量，网页场景按钮和鱼缸共用。
constexpr uint8_t AquariumSceneCount = 11;

bool startAquarium();

// ---- 外部控制接口（网页 / 串口共用，投递请求，下一次刷新生效）----
void aquariumFeed();    // 投食
void aquariumStartle(); // 惊吓：取消投食、清掉鱼食、所有鱼逃出屏幕
void aquariumClear();   // 立即清空鱼缸
void aquariumRelease(); // 立刻放一条鱼进来
void aquariumSalvage(); // 打捞饿死的鱼，活鱼不受影响
void aquariumSetScene(uint8_t value); // 切换底部场景，0=海草 1=珊瑚 2=沉船 3=宝箱 4=沙丘 5=空
void aquariumStarveOne(); // 测试用：让一条活鱼 6 秒内饿死

struct AquariumStats
{
    uint8_t fishVisible; // 当前活着在缸里的鱼
    uint8_t deadFish;    // 翻肚沉底、等着打捞的死鱼
    uint8_t foodPellets; // 还没落完的鱼食
    uint8_t bubbles;     // 正在飘的气泡
    uint8_t fps;         // 鱼缸线程实际帧率
    bool feeding;        // 有鱼正在追食
    uint8_t grownCount;              // grown[] 里有效条目数
    uint8_t grown[AquariumMaxFish];  // 每条可见鱼的体型百分比
    uint8_t scene;                   // 当前场景编号
};

AquariumStats aquariumStats();
