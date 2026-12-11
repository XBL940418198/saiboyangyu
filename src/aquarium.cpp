#include "aquarium.h"
#include "display.h"
#include "interaction.h"
#include "aquarium_fish.h"
#include "fish_names.h"
#include "sdcard.h"

#include <SD_MMC.h>

#include <Preferences.h>

#include <lvgl.h>

#include <cmath>
#include <esp_heap_caps.h>
#include <esp_system.h>

namespace
{
constexpr uint32_t FramePeriodMs = 33;
constexpr float Tau = 6.2831853f;

constexpr int FinPadding = 22;
constexpr size_t MaxFish = AquariumMaxFish;

// ---- 生长系统 ----
constexpr float StartScale = 0.55f;        // 出生体型，所有鱼一样大
constexpr float MaxScale = 1.12f;          // 吃饱后的上限
constexpr float StarveScale = 0.34f;       // 掉到这个尺寸就开始饿死
constexpr float GrowPerPellet = 0.012f;      // 吃掉一颗鱼食长多少：一次投喂 4 颗约 +0.048，单次几乎看不出变化
constexpr float ShrinkRate = 0.00016f;       // 每秒按体型的这个比例缩水：满鱼约 2 小时饿到下限，幼鱼约 50 分钟
constexpr float StarveLingerSeconds = 90.0f; // 掉到下限后还能撑多久，这期间投喂可以救回来
constexpr float FoodCooldownSeconds = 10.0f; // 抢到一颗鱼食后，这么久之内不再抢也不再吃
constexpr size_t FoodCount = 4;
constexpr size_t BubbleCount = 10;
constexpr int MaxSpriteSpan =
    static_cast<int>((FishTextureMaxWidth + FishTextureMaxHeight) * MaxScale) + 2 * FinPadding;
constexpr float FoodFallSpeed = 32.0f;

// 鱼越小，旋转和摆尾需要的余量越小。留白跟着体型收，
// 否则小鱼的包围盒里一半都是空白，白烧 CPU。
inline int finPaddingFor(int height)
{
    const int scaled = static_cast<int>(height * 0.40f);
    return scaled < 12 ? 12 : (scaled > FinPadding ? FinPadding : scaled);
}

enum class SwimState : uint8_t { Hidden, Entering, Roaming, Leaving, Escaping, Dead };

static_assert(LV_COLOR_DEPTH == 16 && LV_COLOR_16_SWAP == 0,
              "Aquarium textures use little-endian RGB565 and 8-bit alpha");

struct FishStyle
{
    const FishTexture *texture;
    float speed;
    float tailAmplitude;
    float beatRate;
    const lv_img_dsc_t *name;
};

constexpr FishStyle FishStyles[] = {
    {&orangeClownfish, 18, 2.2f, 14.0f, &nameCheng},
    {&regalBlueTang, 23, 2.0f, 10.0f, &nameLan},
    {&lemonYellowTang, 19, 1.8f, 9.2f, &nameHuang},
    {&royalGramma, 25, 2.3f, 12.0f, &nameHong},
    // 色相变体：同款体型换配色，零额外运行时开销
    {&roseClownfish, 20, 2.3f, 15.0f, &nameFen},
    {&violetBlueTang, 22, 2.0f, 11.0f, &nameZi},
    {&emeraldTang, 19, 1.9f, 9.6f, &nameLv},
    {&tealGramma, 24, 2.2f, 12.5f, &nameQing},
};
constexpr size_t FishStyleCount = sizeof(FishStyles) / sizeof(FishStyles[0]);

struct Fish
{
    const FishStyle *style;
    lv_obj_t *obj;
    lv_obj_t *nameObj;
    uint8_t *drawBuffer;
    SwimState state;
    int width, height;
    float x, y;
    float heading;
    float speed;
    float targetX, targetY;
    float targetTime;

    float phase;
    float pitch;
    float feedingPose;
    float feedingSide;
    float bank;
    float growth;        // 体型系数，吃食变大、挨饿变小
    float fade;          // 1=正常，0=已饿死消失
    float starveTime;    // 掉到体型下限之后已经撑了多久
    float foodCooldown;  // 抢到鱼食后的冷却，冷却中不追也不吃
    lv_opa_t nameOpa;    // 名字当前的不透明度，避免每帧重设样式
};

struct Particle
{
    float x, y;
    float life;
    int radius;
};

// 底部场景。前 6 个全部程序化绘制不占 flash；Neon 是用户提供的位图背景，
// 存成 RLE 后只有 10 KB，开机解到 PSRAM 里当静态图层用。
enum class SceneId : uint8_t { Seaweed, Coral, Wreck, Treasure, Dunes, Bare, Neon, Reef, Robot, Bear, Helmet, Count };
constexpr uint8_t SceneCount = static_cast<uint8_t>(SceneId::Count);
static_assert(SceneCount == AquariumSceneCount, "场景数量和 aquarium.h 里的声明不一致");

// 水草：底部一丛会随水流轻摆的细叶。
struct Plant
{
    float x;
    float height;
    float phase;
    float sway;
};

constexpr size_t PlantCount = 9;

struct Aquarium
{
    Fish fish[MaxFish];
    Particle food[FoodCount];
    Particle bubbles[BubbleCount];
    Plant plants[PlantCount];
    Fish *feedingFish;
    lv_obj_t *screen;
    lv_obj_t *bgObj;        // 位图背景图层：霓虹静态图 / 珊瑚礁动画共用同一块画布
    lv_img_dsc_t bgDsc;     // 必须和 bgObj 同寿命，LVGL 只存指针
    uint8_t *bgBuffer;      // PSRAM 里的 240×240 RGB565 画布
    uint8_t bgFrame;        // 动画当前帧
    float bgFrameTimer;
    SceneId scene;
    float nextArrival;
    float returnDelay;
    float nextBubbles;
    uint32_t lastTick;
    size_t lastStyle;
    uint16_t frameCount;
    uint32_t fpsMark;
    uint8_t fps;
    bool saveDirty;
    uint32_t lastSaveMs;
};

// 整个固件生命周期只存在一个鱼缸。
Aquarium aquarium{};

// 外部控制请求。网页和主循环在同一个任务里，volatile 足够。
volatile bool requestFeed = false;
volatile bool requestStartle = false;
volatile bool requestClear = false;
volatile bool requestRelease = false;
volatile bool requestSalvage = false;
volatile int8_t requestScene = -1;

float randomBetween(float low, float high)
{
    return low + (high - low) * (esp_random() >> 16) / 65535.0f;
}

float bound(float value, float low, float high)
{
    return fmaxf(low, fminf(value, high));
}

float distanceSquared(float x, float y)
{
    return x * x + y * y;
}

uint16_t shadePixel(uint16_t color, unsigned light)
{
    const unsigned red = ((color >> 11) * light) >> 8;
    const unsigned green = (((color >> 5) & 63) * light) >> 8;
    const unsigned blue = ((color & 31) * light) >> 8;
    return (red << 11) | (green << 5) | blue;
}

// 死鱼泛白：往浅灰白混，颜色被冲掉但轮廓还在，能看出是哪条鱼。
uint16_t palePixel(uint16_t color)
{
    lv_color_t value;
    value.full = color;
    return lv_color_mix(value, lv_color_make(0xE8, 0xEC, 0xEA), 150).full;
}

struct FishPose
{
    float facing;
    float angle;
};

FishPose visualPose(const Fish &fish)
{
    const float horizontal = cosf(fish.heading);
    const float facing = horizontal * (1.0f - fish.feedingPose) + fish.feedingSide * fish.feedingPose;
    // Hold an upright silhouette while the steering heading changes flank.
    const float pitch = atan2f(sinf(fish.heading) * fish.feedingSide,
                              fmaxf(0.0f, horizontal * fish.feedingSide));
    constexpr float MaxPitch = Tau * (88.0f / 360.0f);
    const float angle = bound(pitch, -MaxPitch, MaxPitch) * fish.feedingPose;
    return {facing, angle};
}

void drawFish(lv_event_t *event)
{
    const Fish &fish = *static_cast<const Fish *>(lv_event_get_user_data(event));
    const FishTexture &texture = *fish.style->texture;
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(event);
    lv_area_t bounds;
    lv_obj_get_coords(lv_event_get_target(event), &bounds);

    const FishPose pose = visualPose(fish);
    const bool dead = fish.state == SwimState::Dead;
    const float side = fabsf(pose.facing);
    const float depth = 1.0f - side;
    const int projectedWidth = lroundf(fish.width * (0.62f + 0.38f * side));
    const int projectedHeight = lroundf(fish.height * (1.0f - 0.12f * depth));
    const float blend = bound(1.0f - side / 0.24f, 0.0f, 1.0f);
    const unsigned otherSide = lroundf(128.0f * blend * blend * (3.0f - 2.0f * blend));
    lv_area_t visible;
    if (!_lv_area_intersect(&visible, &bounds, ctx->clip_area))
        return;

    struct Column
    {
        int16_t textureX;
        int16_t shiftY;
        uint16_t light;
    };
    Column columns[FishTextureMaxWidth];
    const int visibleWidth = lv_area_get_width(&visible);
    const int textureRowStep = (texture.height << 12) / projectedHeight;

    for (int x = 0; x < projectedWidth; ++x)
    {
        const float along = (x + 0.5f) / projectedWidth;
        const float u = pose.facing >= 0.0f ? along : 1.0f - along;
        // Keep the head and eye stable. The peduncle and tail transmit most of the stroke.
        const float tail = 1.0f - u;
        const float stroke = sinf(fish.phase - 3.6f * tail);
        const float tailSweep = 0.11f * (1.0f - blend) * u * tail * tail * stroke;
        const float warped = u + depth * (1.0f - blend) * 0.48f * u * tail + tailSweep;
        const int sourceX = static_cast<int>(warped * texture.width);
        const float wave = fish.style->tailAmplitude * tail * tail * stroke;
        const float bend = fish.bank * 6.0f * tail * tail;
        const float tilt = fish.pitch * (1.0f - fish.feedingPose) * (1.0f - 2.0f * tail);
        const float roll = fish.bank * (along - 0.5f) * 7.0f;
        const float rim = fabsf(2.0f * along - 1.0f);
        const float shade = depth * (24.0f * rim + 38.0f * tail * (1.0f - blend));
        columns[x] = {static_cast<int16_t>(sourceX),
                      static_cast<int16_t>(lroundf((wave + bend + tilt) * (1.0f - blend) + roll)),
                      static_cast<uint16_t>(256.0f - shade)};
    }

    // RGB565A8 keeps the color and opacity planes separate for LVGL's software blender.
    auto *color = reinterpret_cast<lv_color_t *>(fish.drawBuffer);
    auto *opacity = reinterpret_cast<lv_opa_t *>(color + lv_area_get_size(&visible));
    // Inverse-map the rotated sprite. One fixed-point increment per axis and pixel
    // keeps the feeding turn inexpensive on the ESP32-S3.
    constexpr int Unit = 4096;
    const int cosine = lroundf(cosf(pose.angle) * Unit);
    const int sine = lroundf(sinf(pose.angle) * Unit);
    const int left = visible.x1 - (bounds.x1 + lv_area_get_width(&bounds) / 2);
    int row = visible.y1 - (bounds.y1 + lv_area_get_height(&bounds) / 2);
    for (int y = visible.y1; y <= visible.y2; ++y, ++row)
    {
        int localX = left * cosine + row * sine + (projectedWidth / 2 * Unit);
        int localY = row * cosine - left * sine + (projectedHeight / 2 * Unit);
        for (int x = 0; x < visibleWidth; ++x, ++color, ++opacity, localX += cosine, localY -= sine)
        {
            const unsigned column = localX >> 12;
            if (column >= static_cast<unsigned>(projectedWidth))
            {
                color->full = 0;
                *opacity = LV_OPA_TRANSP;
                continue;
            }
            const Column &sample = columns[column];
            const int imageY = (localY >> 12) - sample.shiftY;
            if (imageY < 0 || imageY >= projectedHeight)
            {
                color->full = 0;
                *opacity = LV_OPA_TRANSP;
                continue;
            }
            const int sourceY = (imageY * textureRowStep + 16) >> 12;
            // 死鱼肚皮朝上：把取样行上下翻转即可，不用另做一套贴图。
            const int sampleY = dead ? (texture.height - 1 - sourceY) : sourceY;
            const uint8_t *source = texture.pixels + 3 * (sampleY * texture.width + sample.textureX);
            uint16_t pixel = source[0] | (source[1] << 8);
            unsigned alpha = source[2];
            if (otherSide)
            {
                const uint8_t *mirror = texture.pixels + 3 * (sampleY * texture.width +
                                                    (texture.width - 1 - sample.textureX));
                const unsigned a = alpha * (256U - otherSide);
                const unsigned b = mirror[2] * otherSide;
                const unsigned combined = a + b;
                if (combined)
                {
                    lv_color_t first;
                    first.full = pixel;
                    lv_color_t second;
                    second.full = mirror[0] | (mirror[1] << 8);
                    pixel = lv_color_mix(second, first, (b * 255U) / combined).full;
                }
                alpha = combined >> 8;
            }
            color->full = dead ? palePixel(shadePixel(pixel, sample.light))
                               : shadePixel(pixel, sample.light);
            *opacity = static_cast<lv_opa_t>(alpha * fish.fade);
        }
    }

    lv_draw_img_dsc_t image;
    lv_draw_img_dsc_init(&image);
    lv_draw_img_decoded(ctx, &image, &visible, fish.drawBuffer, LV_IMG_CF_RGB565A8);
}

void placeFish(Fish &fish)
{
    const float angle = visualPose(fish).angle;
    const float c = fabsf(cosf(angle));
    const float s = fabsf(sinf(angle));
    const int paddedHeight = fish.height + 2 * finPaddingFor(fish.height);
    const int width = static_cast<int>(ceilf(c * fish.width + s * paddedHeight));
    const int height = static_cast<int>(ceilf(s * fish.width + c * paddedHeight));
    lv_obj_set_size(fish.obj, width, height);
    lv_obj_set_pos(fish.obj, lroundf(fish.x) - width / 2, lroundf(fish.y) - height / 2);
    lv_obj_invalidate(fish.obj);

    if (fish.nameObj)
    {
        const int nameW = fish.style->name->header.w;
        const int nameH = fish.style->name->header.h;
        // 名字挂在鱼背上沿，跟着鱼一起平移。
        lv_obj_set_pos(fish.nameObj, lroundf(fish.x) - nameW / 2,
                       lroundf(fish.y) - fish.height / 2 - nameH - 3);
        // 名字越暗说明越饿，相当于一条不占地方的血条。
        const float health =
            bound((fish.growth - StarveScale) / (MaxScale - StarveScale), 0.0f, 1.0f);
        const lv_opa_t opa = static_cast<lv_opa_t>((110.0f + 145.0f * health) * fish.fade);
        if (opa != fish.nameOpa)
        {
            fish.nameOpa = opa;
            lv_obj_set_style_img_opa(fish.nameObj, opa, 0);
        }
    }
}

void chooseTarget(Fish &fish)
{
    const float marginX = fish.width * 0.5f + 13.0f;
    const float marginY = fish.height * 0.5f + 18.0f;
    fish.targetX = randomBetween(marginX, DisplayWidth - marginX);
    fish.targetY = bound(fish.y + randomBetween(-52.0f, 52.0f), marginY, DisplayHeight - marginY);
    if (fabsf(fish.targetX - fish.x) < 48.0f)
        fish.targetX = fish.x < DisplayWidth / 2 ? DisplayWidth - marginX : marginX;
    fish.targetTime = randomBetween(5.0f, 9.0f);
}

void spawnFish(Aquarium &aquarium, Fish &fish, bool alreadyVisible)
{
    bool occupied[FishStyleCount]{};
    for (const Fish &other : aquarium.fish)
    {
        if (other.state != SwimState::Hidden)
            occupied[other.style - FishStyles] = true;
    }
    // There are more species than slots, so a newcomer can be a different color.
    aquarium.lastStyle = (aquarium.lastStyle + 1U) % FishStyleCount;
    for (size_t tries = 0; tries < FishStyleCount && occupied[aquarium.lastStyle]; ++tries)
        aquarium.lastStyle = (aquarium.lastStyle + 1U) % FishStyleCount;
    fish.style = &FishStyles[aquarium.lastStyle];
    fish.growth = StartScale;
    fish.fade = 1.0f;
    fish.starveTime = 0.0f;
    fish.foodCooldown = 0.0f;
    fish.nameOpa = 0; // 0 是哨兵值，强制 placeFish 第一次就写入正确透明度
    fish.width = lroundf(fish.style->texture->width * fish.growth);
    fish.height = lroundf(fish.style->texture->height * fish.growth);
    const bool fromLeft = (esp_random() & 1U) != 0;
    const float margin = fish.height * 0.5f + 24.0f;
    fish.x = alreadyVisible ? randomBetween(75, 165)
                            : (fromLeft ? -fish.width * 0.5f - 3.0f : DisplayWidth + fish.width * 0.5f + 3.0f);
    fish.y = randomBetween(margin, DisplayHeight - margin);
    fish.heading = fromLeft ? 0.0f : Tau * 0.5f;
    fish.speed = fish.style->speed;
    fish.phase = randomBetween(0.0f, Tau);
    fish.pitch = 0.0f;
    fish.feedingPose = 0.0f;
    fish.feedingSide = fromLeft ? 1.0f : -1.0f;
    fish.bank = 0.0f;
    fish.targetTime = randomBetween(2.5f, 5.5f);
    fish.state = alreadyVisible ? SwimState::Roaming : SwimState::Entering;
    chooseTarget(fish);
    placeFish(fish);
    if (fish.nameObj)
    {
        lv_img_set_src(fish.nameObj, fish.style->name);
        lv_obj_clear_flag(fish.nameObj, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_clear_flag(fish.obj, LV_OBJ_FLAG_HIDDEN);
    aquarium.saveDirty = true;
}

// ---- 底部场景（全部程序化绘制，不占 flash）----

void initPlants(Aquarium &aquarium)
{
    const float step = (DisplayWidth - 26.0f) / (PlantCount - 1);
    for (size_t i = 0; i < PlantCount; ++i)
    {
        Plant &plant = aquarium.plants[i];
        plant.x = 13.0f + step * i + randomBetween(-6.0f, 6.0f);
        plant.height = randomBetween(34.0f, 92.0f);
        plant.phase = randomBetween(0.0f, Tau);
        plant.sway = randomBetween(4.0f, 10.0f);
    }
}

// 确定性伪随机：同一组 (场景, 序号) 每次算出来都一样，
// 所以场景几何不用存数组，切换和重绘都不花 RAM。
float hashUnit(uint32_t a, uint32_t b)
{
    uint32_t x = a * 374761393u + b * 668265263u;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return static_cast<float>(x & 0xFFFFu) / 65535.0f;
}

void fillRect(lv_draw_ctx_t *ctx, lv_draw_rect_dsc_t &dsc, int x1, int y1, int x2, int y2,
              uint32_t color)
{
    dsc.bg_color = lv_color_hex(color);
    lv_area_t area = {static_cast<lv_coord_t>(x1), static_cast<lv_coord_t>(y1),
                      static_cast<lv_coord_t>(x2), static_cast<lv_coord_t>(y2)};
    lv_draw_rect(ctx, &dsc, &area);
}

void stroke(lv_draw_ctx_t *ctx, lv_draw_line_dsc_t &dsc, float x0, float y0, float x1, float y1,
            uint32_t color, int width)
{
    dsc.color = lv_color_hex(color);
    dsc.width = width;
    lv_point_t a = {static_cast<lv_coord_t>(lroundf(x0)), static_cast<lv_coord_t>(lroundf(y0))};
    lv_point_t b = {static_cast<lv_coord_t>(lroundf(x1)), static_cast<lv_coord_t>(lroundf(y1))};
    lv_draw_line(ctx, &dsc, &a, &b);
}

// 场景 0：海草丛（默认，会随水流摆动）
void drawSeaweed(lv_draw_ctx_t *ctx, const lv_area_t *clip, lv_draw_rect_dsc_t &dsc, float t)
{
    constexpr int Segments = 16;
    const lv_color_t deep = lv_color_hex(0x10321f);
    const lv_color_t tip = lv_color_hex(0x54c47a);

    for (const Plant &plant : aquarium.plants)
    {
        if (plant.x + plant.sway + 12.0f < clip->x1 || plant.x - plant.sway - 12.0f > clip->x2)
            continue;

        const float segHeight = plant.height / Segments;
        for (int i = 0; i < Segments; ++i)
        {
            const float f = static_cast<float>(i + 1) / Segments; // 0 底部 → 1 顶端
            const float bend = sinf(plant.phase + t * 0.9f + f * 2.2f) * plant.sway * f;
            const int x = lroundf(plant.x + bend);
            const int y = lroundf(DisplayHeight - plant.height * f);
            dsc.bg_color = lv_color_mix(deep, tip, static_cast<uint8_t>(f * 255.0f));

            lv_area_t segment = {static_cast<lv_coord_t>(x - 1),
                                 static_cast<lv_coord_t>(lroundf(y - segHeight)),
                                 static_cast<lv_coord_t>(x + 1), static_cast<lv_coord_t>(y)};
            lv_draw_rect(ctx, &dsc, &segment);

            if (i % 5 == 2)
            {
                const int dir = (i % 10 == 2) ? 1 : -1;
                lv_area_t leaf = {static_cast<lv_coord_t>(dir > 0 ? x : x - 7),
                                  static_cast<lv_coord_t>(y - 1),
                                  static_cast<lv_coord_t>(dir > 0 ? x + 7 : x),
                                  static_cast<lv_coord_t>(y + 1)};
                lv_draw_rect(ctx, &dsc, &leaf);
            }
        }
    }
}

// 场景 1：珊瑚礁
void drawCoral(lv_draw_ctx_t *ctx, lv_draw_rect_dsc_t &dsc, lv_draw_line_dsc_t &line, float t)
{
    fillRect(ctx, dsc, 0, DisplayHeight - 10, DisplayWidth - 1, DisplayHeight - 1, 0x241d12);
    fillRect(ctx, dsc, 0, DisplayHeight - 4, DisplayWidth - 1, DisplayHeight - 1, 0x30261a);

    for (int i = 0; i < 4; ++i)
    {
        const int x = 22 + i * 58 + static_cast<int>(hashUnit(i, 11) * 18.0f);
        const int w = 9 + static_cast<int>(hashUnit(i, 12) * 9.0f);
        const int h = 5 + static_cast<int>(hashUnit(i, 13) * 6.0f);
        fillRect(ctx, dsc, x - w, DisplayHeight - 12 - h, x + w, DisplayHeight - 10, 0x1b2430);
    }

    for (int i = 0; i < 5; ++i)
    {
        const float bx = 24.0f + i * 48.0f + hashUnit(i, 1) * 16.0f;
        const float height = 20.0f + hashUnit(i, 2) * 30.0f;
        const uint32_t color = (i % 3 == 0) ? 0x8e3a52 : ((i % 3 == 1) ? 0x8a4a2a : 0x4a3568);
        const float top = DisplayHeight - 10.0f - height;
        const float sway = sinf(t * 0.7f + i) * 2.0f;

        stroke(ctx, line, bx, DisplayHeight - 10, bx + sway, top, color, 3);
        for (int b = 0; b < 2; ++b)
        {
            const float dir = (b == 0) ? -1.0f : 1.0f;
            const float y0 = top + height * (0.35f + 0.28f * b);
            const float y1 = y0 - height * (0.28f + 0.14f * b);
            stroke(ctx, line, bx + sway * 0.6f, y0, bx + dir * (7.0f + 4.0f * b) + sway, y1, color,
                   2);
        }
    }
}

// 场景 2：沉船
void drawWreck(lv_draw_ctx_t *ctx, lv_draw_rect_dsc_t &dsc, lv_draw_line_dsc_t &line)
{
    fillRect(ctx, dsc, 0, DisplayHeight - 9, DisplayWidth - 1, DisplayHeight - 1, 0x241d12);

    const int hullTop = 178;
    const int hullBottom = DisplayHeight - 9;
    for (int y = hullTop; y < hullBottom; y += 2)
    {
        const float f = static_cast<float>(y - hullTop) / (hullBottom - hullTop);
        const int half = 24 + static_cast<int>(f * 20.0f);
        fillRect(ctx, dsc, 126 - half, y, 126 + half, y + 1, (y < hullTop + 4) ? 0x3a2c1c : 0x2a2015);
    }

    stroke(ctx, line, 102, hullTop, 150, hullTop, 0x4a3a26, 2);
    stroke(ctx, line, 124, hullTop, 110, hullTop - 44, 0x3a2c1c, 3);
    stroke(ctx, line, 110, hullTop - 44, 132, hullTop - 58, 0x3a2c1c, 2);
    fillRect(ctx, dsc, 116, hullTop + 10, 124, hullTop + 17, 0x0d141c);
    fillRect(ctx, dsc, 136, hullTop + 10, 144, hullTop + 17, 0x0d141c);
}

// 场景 3：宝箱
void drawTreasure(lv_draw_ctx_t *ctx, lv_draw_rect_dsc_t &dsc)
{
    fillRect(ctx, dsc, 0, DisplayHeight - 8, DisplayWidth - 1, DisplayHeight - 1, 0x241d12);

    const int cx = 120;
    const int top = 198;
    const int bottom = DisplayHeight - 10;
    fillRect(ctx, dsc, cx - 26, top, cx + 26, bottom, 0x3a2a18);
    fillRect(ctx, dsc, cx - 26, top - 14, cx + 26, top - 2, 0x4a3520);
    fillRect(ctx, dsc, cx - 26, top - 2, cx + 26, top + 2, 0x6a4a22);
    fillRect(ctx, dsc, cx - 5, top - 6, cx + 5, top + 9, 0x8a6a26);
    fillRect(ctx, dsc, cx - 20, top + 2, cx - 17, bottom - 1, 0x4a3520);
    fillRect(ctx, dsc, cx + 17, top + 2, cx + 20, bottom - 1, 0x4a3520);

    for (int i = 0; i < 9; ++i)
    {
        const int x = 34 + static_cast<int>(hashUnit(i, 3) * 172.0f);
        const int y = DisplayHeight - 12 + static_cast<int>(hashUnit(i, 4) * 6.0f);
        fillRect(ctx, dsc, x, y, x + 3, y + 2, 0x9a7a20);
    }
}

// 场景 4：沙丘
void drawDunes(lv_draw_ctx_t *ctx, lv_draw_rect_dsc_t &dsc)
{
    const uint32_t rings[3] = {0x1c2a30, 0x24343a, 0x2c3e42};
    for (int d = 0; d < 3; ++d)
    {
        const int baseY = DisplayHeight - 4 - d * 7;
        const int halfSpan = 96 - d * 26;
        const int centre = 120 + (d == 1 ? 58 : (d == 2 ? -52 : 0));
        for (int y = baseY - 10; y <= baseY; ++y)
        {
            const float f = static_cast<float>(y - (baseY - 10)) / 10.0f;
            const int half = static_cast<int>(halfSpan * sqrtf(f));
            fillRect(ctx, dsc, centre - half, y, centre + half, y, rings[d]);
        }
    }
    for (int i = 0; i < 5; ++i)
    {
        const int x = 20 + static_cast<int>(hashUnit(i, 21) * 196.0f);
        fillRect(ctx, dsc, x, DisplayHeight - 9, x + 4, DisplayHeight - 7, 0x2a3438);
    }
}

// ---- 位图场景：图存在 SD 卡上，flash 只放代码 ----
//
// 文件格式（/scenes/*.bin，全部小端）：
//   0   "CFSC"
//   4   u16 帧数
//   6   u16 每帧毫秒
//   8   u16 宽（240）
//   10  u16 高（240）
//   12  u32 偏移表[帧数]      偏移相对「数据区起点」
//   ... RLE 数据区            每项 3 字节：颜色低/高 + 连续像素数
//
// 换帧时只读一帧的 RLE（十几到几十 KB），解码进 PSRAM 画布再整块重绘，
// 不占 flash，也不像整帧 115 KB 那样把 loop 卡住。

struct SdSceneSpec
{
    const char *path;
    uint8_t frames;
    uint16_t frameMs;
};

constexpr SdSceneSpec SdScenes[] = {
    {"/scenes/neon.bin", 1, 0},      // 霓虹，静态
    {"/scenes/reef.bin", 8, 180},    // 珊瑚礁循环
    {"/scenes/robot.bin", 8, 170},   // 机器人
    {"/scenes/bear.bin", 8, 170},    // 布偶熊
    {"/scenes/helmet.bin", 8, 170},  // 潜水头盔
};
constexpr uint8_t SdSceneCount = sizeof(SdScenes) / sizeof(SdScenes[0]);
constexpr uint32_t SdHeaderSize = 12;
constexpr uint32_t SdBlobLimit = 64 * 1024;

static_assert(static_cast<uint8_t>(SceneId::Count) - static_cast<uint8_t>(SceneId::Neon) == SdSceneCount,
              "位图场景数量和 SdScenes 表对不上");

File sdSceneFile;
int8_t sdSceneOpen = -1;
uint8_t *sdBlob = nullptr;

constexpr uint8_t SceneIndex(SceneId id)
{
    return static_cast<uint8_t>(id);
}

bool isBitmapScene(uint8_t scene)
{
    return scene >= SceneIndex(SceneId::Neon) && scene < SceneIndex(SceneId::Count);
}

const SdSceneSpec *sdSpecFor(uint8_t scene)
{
    if (!isBitmapScene(scene))
        return nullptr;
    return &SdScenes[scene - SceneIndex(SceneId::Neon)];
}

void decodeRleInto(uint16_t *buffer, const uint8_t *source, uint32_t size)
{
    constexpr size_t pixels = 240u * 240u;
    size_t out = 0;
    for (uint32_t i = 0; i + 2 < size && out < pixels; i += 3)
    {
        const uint16_t color = static_cast<uint16_t>(source[i] | (source[i + 1] << 8));
        const unsigned count = source[i + 2];
        for (unsigned k = 0; k < count && out < pixels; ++k)
            buffer[out++] = color;
    }
}

uint32_t readU32(File &file)
{
    uint8_t raw[4] = {0, 0, 0, 0};
    file.read(raw, 4);
    return static_cast<uint32_t>(raw[0]) | (static_cast<uint32_t>(raw[1]) << 8) |
           (static_cast<uint32_t>(raw[2]) << 16) | (static_cast<uint32_t>(raw[3]) << 24);
}

bool openSdScene(uint8_t index)
{
    if (!sdCardReady() || index >= SdSceneCount)
        return false;
    if (sdSceneOpen == static_cast<int8_t>(index) && sdSceneFile)
        return true;

    if (sdSceneFile)
        sdSceneFile.close();
    sdSceneOpen = -1;
    sdSceneFile = SD_MMC.open(SdScenes[index].path, FILE_READ);
    if (!sdSceneFile)
        return false;
    sdSceneOpen = static_cast<int8_t>(index);
    return true;
}

bool showSdFrame(Aquarium &aquarium, uint8_t scene, uint8_t frame)
{
    const SdSceneSpec *spec = sdSpecFor(scene);
    if (!spec || !aquarium.bgBuffer || !aquarium.bgObj || !sdBlob)
        return false;
    if (frame >= spec->frames)
        return false;

    const uint8_t index = static_cast<uint8_t>(scene - SceneIndex(SceneId::Neon));
    if (!openSdScene(index))
        return false;

    const uint32_t frames = spec->frames;
    const uint32_t dataBase = SdHeaderSize + 4u * frames;

    if (!sdSceneFile.seek(SdHeaderSize + 4u * frame))
        return false;
    const uint32_t begin = readU32(sdSceneFile);
    uint32_t end = static_cast<uint32_t>(sdSceneFile.size()) - dataBase;
    if (frame + 1 < frames)
    {
        if (!sdSceneFile.seek(SdHeaderSize + 4u * (frame + 1)))
            return false;
        end = readU32(sdSceneFile);
    }
    if (end <= begin || end - begin > SdBlobLimit)
        return false;

    const uint32_t size = end - begin;
    if (!sdSceneFile.seek(dataBase + begin))
        return false;
    if (sdSceneFile.read(sdBlob, size) != size)
        return false;

    decodeRleInto(reinterpret_cast<uint16_t *>(aquarium.bgBuffer), sdBlob, size);
    lv_obj_invalidate(aquarium.bgObj); // 画布变了，必须整块重绘
    return true;
}

bool buildBitmapBackground(Aquarium &aquarium)
{
    constexpr size_t pixels = 240u * 240u;
    aquarium.bgBuffer =
        static_cast<uint8_t *>(heap_caps_malloc(pixels * sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    sdBlob = static_cast<uint8_t *>(heap_caps_malloc(SdBlobLimit, MALLOC_CAP_SPIRAM));
    if (!aquarium.bgBuffer || !sdBlob)
        return false;

    aquarium.bgDsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    aquarium.bgDsc.header.always_zero = 0;
    aquarium.bgDsc.header.reserved = 0;
    aquarium.bgDsc.header.w = 240;
    aquarium.bgDsc.header.h = 240;
    aquarium.bgDsc.data_size = pixels * sizeof(uint16_t);
    aquarium.bgDsc.data = aquarium.bgBuffer;

    aquarium.bgObj = lv_img_create(aquarium.screen);
    lv_obj_remove_style_all(aquarium.bgObj);
    lv_img_set_src(aquarium.bgObj, &aquarium.bgDsc);
    lv_obj_set_pos(aquarium.bgObj, 0, 0);
    lv_obj_clear_flag(aquarium.bgObj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_move_background(aquarium.bgObj); // 压到最底层，鱼和气泡都在它上面
    lv_obj_add_flag(aquarium.bgObj, LV_OBJ_FLAG_HIDDEN);
    return true;
}

// 切场景时决定位图图层是否显示、显示哪一帧。
void applySceneLayer(Aquarium &aquarium)
{
    if (!aquarium.bgObj)
        return;

    const uint8_t scene = SceneIndex(aquarium.scene);
    const SdSceneSpec *spec = sdSpecFor(scene);
    if (!spec)
    {
        lv_obj_add_flag(aquarium.bgObj, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    lv_obj_clear_flag(aquarium.bgObj, LV_OBJ_FLAG_HIDDEN);
    aquarium.bgFrame = 0;
    aquarium.bgFrameTimer = spec->frameMs * 0.001f;
    if (!showSdFrame(aquarium, scene, 0))
        logAquariumEvent("sd scene unavailable", scene); // 没插卡或文件缺失，保持黑底
}

// 挂在屏幕的 DRAW_MAIN 上，先于子对象绘制，所以鱼会从场景前面游过去。
void drawScenery(lv_event_t *event)
{
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(event);
    const lv_area_t *clip = ctx->clip_area;
    const float t = static_cast<float>(lv_tick_get()) * 0.001f;

    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_opa = LV_OPA_COVER;

    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.opa = LV_OPA_COVER;
    line.round_start = 1;
    line.round_end = 1;

    // bitmap scenes are drawn by the bg layer; Bare draws nothing
    if (aquarium.scene == SceneId::Bare || isBitmapScene(SceneIndex(aquarium.scene)))
        return;

    switch (aquarium.scene)
    {
    case SceneId::Coral:
        drawCoral(ctx, dsc, line, t);
        break;
    case SceneId::Wreck:
        drawWreck(ctx, dsc, line);
        break;
    case SceneId::Treasure:
        drawTreasure(ctx, dsc);
        break;
    case SceneId::Dunes:
        drawDunes(ctx, dsc);
        break;
    case SceneId::Seaweed:
    case SceneId::Count:
    default:
        drawSeaweed(ctx, clip, dsc, t);
        break;
    }
}

// ---- NVS 持久化：把 6 条鱼的身份、体型和存活状态存下来，重启后原样恢复 ----

constexpr uint8_t SchoolVersion = 1;
constexpr uint32_t SaveMinIntervalMs = 60000; // 有变化时最多一分钟写一次，避免磨损 NVS
constexpr size_t SchoolRecordSize = 1 + MaxFish * 4;

Preferences schoolPrefs;

void saveSchool(const Aquarium &aquarium)
{
    uint8_t buffer[SchoolRecordSize];
    size_t size = 0;
    buffer[size++] = SchoolVersion;
    for (const Fish &fish : aquarium.fish)
    {
        // 0=空位 1=活鱼 2=死鱼（翻肚沉底，等打捞）
        const uint8_t status = fish.state == SwimState::Hidden
                                   ? 0
                                   : (fish.state == SwimState::Dead ? 2 : 1);
        buffer[size++] = static_cast<uint8_t>(fish.style - FishStyles);
        buffer[size++] = status;
        const uint16_t growth = static_cast<uint16_t>(bound(fish.growth, 0.0f, 3.0f) * 1000.0f);
        buffer[size++] = static_cast<uint8_t>(growth & 0xFFU);
        buffer[size++] = static_cast<uint8_t>(growth >> 8);
    }
    schoolPrefs.putBytes("school", buffer, size);
}

bool restoreFish(Aquarium &aquarium, Fish &fish, uint8_t style, uint16_t growthMilli, bool dead)
{
    if (style >= FishStyleCount)
        return false;
    fish.style = &FishStyles[style];
    fish.growth = bound(growthMilli * 0.001f, StarveScale, MaxScale);
    fish.fade = 1.0f;
    fish.starveTime = 0.0f;
    fish.foodCooldown = 0.0f;
    fish.nameOpa = 0;
    fish.width = lroundf(fish.style->texture->width * fish.growth);
    fish.height = lroundf(fish.style->texture->height * fish.growth);
    const float margin = fish.height * 0.5f + 24.0f;
    fish.x = randomBetween(70.0f, DisplayWidth - 70.0f);
    fish.y = randomBetween(margin, DisplayHeight - margin);
    fish.heading = (esp_random() & 1U) ? 0.0f : Tau * 0.5f;
    fish.speed = fish.style->speed;
    fish.phase = randomBetween(0.0f, Tau);
    fish.pitch = 0.0f;
    fish.feedingPose = 0.0f;
    fish.feedingSide = 1.0f;
    fish.bank = 0.0f;
    fish.targetTime = randomBetween(2.5f, 5.5f);
    fish.state = dead ? SwimState::Dead : SwimState::Roaming;
    if (dead)
    {
        fish.heading = 0.0f;
        fish.y = DisplayHeight - fish.height * 0.5f - 3.0f;
    }
    chooseTarget(fish);
    placeFish(fish);
    if (fish.nameObj)
    {
        lv_img_set_src(fish.nameObj, fish.style->name);
        lv_obj_clear_flag(fish.nameObj, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_clear_flag(fish.obj, LV_OBJ_FLAG_HIDDEN);
    return true;
}

bool loadSchool(Aquarium &aquarium)
{
    if (!schoolPrefs.isKey("school") || schoolPrefs.getBytesLength("school") != SchoolRecordSize)
        return false;

    uint8_t buffer[SchoolRecordSize];
    schoolPrefs.getBytes("school", buffer, SchoolRecordSize);
    if (buffer[0] != SchoolVersion)
        return false;

    bool restored = false;
    for (size_t i = 0; i < MaxFish; ++i)
    {
        const uint8_t style = buffer[1 + i * 4];
        const uint8_t status = buffer[1 + i * 4 + 1];
        const uint16_t growth = static_cast<uint16_t>(buffer[1 + i * 4 + 2] |
                                                      (buffer[1 + i * 4 + 3] << 8));
        if (status == 0)
            continue;
        if (restoreFish(aquarium, aquarium.fish[i], style, growth, status == 2))
        {
            aquarium.lastStyle = style;
            restored = true;
        }
    }
    return restored;
}

void updateFish(Aquarium &aquarium, Fish &fish, const AquariumInput &input,
                const Particle *food, float dt)
{
    if (fish.state == SwimState::Hidden)
        return;

    if (fish.state == SwimState::Dead)
    {
        // 翻肚沉底，一动不动；只有手机点「打捞」才会被清走。
        const float restY = DisplayHeight - fish.height * 0.5f - 3.0f;
        fish.y += (restY - fish.y) * fminf(1.0f, dt * 2.4f);
        fish.x = bound(fish.x, fish.width * 0.5f + 4.0f, DisplayWidth - fish.width * 0.5f - 4.0f);
        fish.heading = 0.0f;
        fish.bank = 0.0f;
        fish.pitch = 0.0f;
        fish.feedingPose = 0.0f;
        placeFish(fish);
        return;
    }

    // 刚抢到鱼食的鱼进入冷却：不追食，moveParticles 里也不会让它再吃。
    if (fish.foodCooldown > 0.0f)
    {
        fish.foodCooldown = fmaxf(0.0f, fish.foodCooldown - dt);
        food = nullptr;
    }

    // 体型：不吃东西就一直缓慢缩小，缩到下限后淡出消失（饿死）。
    // 逃跑途中不消耗，避免正在飞出去的鱼突然蒸发。
    if (fish.state != SwimState::Escaping)
        fish.growth = fmaxf(StarveScale, fish.growth - ShrinkRate * fish.growth * dt);

    const int grownWidth = lroundf(fish.style->texture->width * fish.growth);
    const int grownHeight = lroundf(fish.style->texture->height * fish.growth);
    if (grownWidth != fish.width || grownHeight != fish.height)
    {
        fish.width = grownWidth;
        fish.height = grownHeight;
    }

    if (fish.growth <= StarveScale)
    {
        // 掉到下限先进入濒死期，这段时间投喂还能救回来。
        fish.starveTime += dt;
        if (fish.starveTime >= StarveLingerSeconds)
        {
            // 不再淡出消失，改成翻肚沉底，等主人来打捞。
            fish.state = SwimState::Dead;
            fish.fade = 1.0f;
            fish.bank = 0.0f;
            fish.pitch = 0.0f;
            fish.feedingPose = 0.0f;
            if (aquarium.feedingFish == &fish)
                aquarium.feedingFish = nullptr;
            logAquariumEvent("fish starved", 1);
            saveSchool(aquarium); // 减员是重要事件，立刻落盘
            return;
        }
    }
    else
    {
        // 吃到东西就把濒死计时和透明度一起恢复。
        fish.starveTime = 0.0f;
        fish.fade = 1.0f;
    }

    const float halfWidth = fish.width * 0.5f;
    const float marginY = fish.height * 0.5f + 13.0f;
    if (fish.state == SwimState::Entering && fish.x >= halfWidth + 6 && fish.x <= DisplayWidth - halfWidth - 6)
    {
        fish.state = SwimState::Roaming;
        chooseTarget(fish);
    }
    const bool escaping = fish.state == SwimState::Escaping;
    if (fish.state == SwimState::Roaming)
    {
        // 鱼不再自己游出屏幕，只在被惊吓（Escaping）或饿死时才离开。
        fish.targetTime -= dt;
        if (!food && (fish.targetTime <= 0.0f ||
                      distanceSquared(fish.targetX - fish.x, fish.targetY - fish.y) < 18 * 18))
            chooseTarget(fish);
    }

    float dx = fish.targetX - fish.x;
    float dy = fish.targetY - fish.y;
    if (food)
    {
        dx = food->x - fish.x;
        // Aim ahead of the falling pellet so the nose and pellet meet.
        const float lead = bound(hypotf(dx, food->y - fish.y) * 0.22f, 2.0f, 13.0f);
        dy = food->y + lead - fish.y;
        if (fish.feedingPose == 0.0f)
            fish.feedingSide = copysignf(1.0f, cosf(fish.heading));
    }
    // Change flanks near a horizontal heading. Stay on the same flank while
    // swimming nearly vertically so the dorsal fin does not flip sides.
    const float flank = cosf(fish.heading) * fish.feedingSide;
    const float wantPose = food ? bound((flank + 0.65f) / 0.40f, 0.0f, 1.0f) : 0.0f;
    fish.feedingPose += (wantPose - fish.feedingPose) * fminf(6.5f * dt, 1.0f);
    if (fish.feedingPose < 0.01f)
        fish.feedingPose = 0.0f;
    if (fish.state == SwimState::Roaming && !food)
    {
        for (const Fish &other : aquarium.fish)
        {
            if (&other == &fish || other.state == SwimState::Hidden)
                continue;
            const float awayX = fish.x - other.x;
            const float awayY = (fish.y - other.y) * 1.4f;
            const float distance = sqrtf(distanceSquared(awayX, awayY));
            if (distance > 1.0f && distance < 44.0f)
            {
                const float push = (44.0f - distance) * 0.7f / distance;
                dx += awayX * push;
                dy += awayY * push;
            }
        }
        dx += input.currentX * 30.0f;
        dy += input.currentY * 26.0f;
        // Turn back into the display before the tail reaches the edge.
        if (fish.x < halfWidth + 10)
            dx += (halfWidth + 10 - fish.x) * 5;
        if (fish.x > DisplayWidth - halfWidth - 10)
            dx -= (fish.x - (DisplayWidth - halfWidth - 10)) * 5;
    }
    const float heading = atan2f(food ? dy : dy * 0.9f, dx);
    const float turn = remainderf(heading - fish.heading, Tau);
    const float turnRate = escaping ? 15.0f : (food ? 3.4f : 2.6f);
    fish.heading = remainderf(fish.heading + bound(turn, -turnRate * dt, turnRate * dt), Tau);
    fish.bank += (bound(turn * 0.9f, -1.0f, 1.0f) - fish.bank) * fminf(6.0f * dt, 1.0f);
    const float glide = 0.5f + 0.5f * cosf(fish.phase * 0.5f);
    float speed = fish.style->speed * (0.70f + 0.35f * glide);
    if (food)
    {
        const float distanceToMouth = hypotf(dx, dy) - fish.width * 0.43f;
        const float aligned = bound((cosf(turn) + 0.1f) / 1.1f, 0.0f, 1.0f);
        speed = bound(distanceToMouth * 2.1f + 8.0f, 4.0f, 54.0f) * aligned;
    }
    if (escaping)
        speed = 115.0f + fish.style->speed;
    const float acceleration = escaping ? 14.0f : (food ? 7.0f : 3.0f);
    fish.speed += (speed - fish.speed) * fminf(acceleration * dt, 1.0f);
    const float movementSpeed = escaping ? fish.speed * fmaxf(0.0f, cosf(heading - fish.heading)) : fish.speed;
    const float vertical = sinf(fish.heading);
    fish.x += cosf(fish.heading) * movementSpeed * dt;
    const float movementScale = food ? 1.0f : 0.74f;
    fish.y = bound(fish.y + vertical * movementSpeed * movementScale * dt, marginY, DisplayHeight - marginY);
    if (fish.state == SwimState::Roaming)
        fish.x = bound(fish.x, halfWidth + 2, DisplayWidth - halfWidth - 2);
    fish.pitch = vertical * 4.5f;
    const float strokeRate = escaping ? 2.2f : 0.78f + 0.35f * glide;
    fish.phase = fmodf(fish.phase + fish.style->beatRate * strokeRate * dt, 2.0f * Tau);

    if ((fish.state == SwimState::Leaving || escaping) &&
        (fish.x < -halfWidth - 3 || fish.x > DisplayWidth + halfWidth + 3))
    {
        fish.state = SwimState::Hidden;
        lv_obj_add_flag(fish.obj, LV_OBJ_FLAG_HIDDEN);
        if (fish.nameObj)
            lv_obj_add_flag(fish.nameObj, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    placeFish(fish);
}

void startleFish(Aquarium &aquarium)
{
    unsigned moved = 0;
    for (Fish &fish : aquarium.fish)
    {
        if (fish.state == SwimState::Hidden || fish.state == SwimState::Escaping ||
            fish.state == SwimState::Dead)
            continue;

        const float halfWidth = fish.width * 0.5f;
        const float marginY = fish.height * 0.5f + 13.0f;
        fish.state = SwimState::Escaping;
        fish.targetX = fish.x <= DisplayWidth * 0.5f ? -halfWidth - 12.0f : DisplayWidth + halfWidth + 12.0f;
        fish.targetY = bound(fish.y + randomBetween(-16.0f, 16.0f), marginY, DisplayHeight - marginY);
        ++moved;
    }
    if (moved != 0)
        aquarium.returnDelay = 1.1f;
    logAquariumEvent("shake response", moved);
}

lv_area_t particleArea(const Particle &particle, int padding)
{
    const int x = lroundf(particle.x);
    const int y = lroundf(particle.y);
    const int radius = particle.radius + padding;
    lv_area_t area;
    lv_area_set(&area, x - radius, y - radius, x + radius, y + radius);
    return area;
}

void invalidateParticle(lv_obj_t *screen, const Particle &particle)
{
    const lv_area_t area = particleArea(particle, 1);
    lv_obj_invalidate_area(screen, &area);
}

void cancelFeeding(Aquarium &aquarium)
{
    aquarium.feedingFish = nullptr;
    unsigned removed = 0;
    for (Particle &pellet : aquarium.food)
    {
        if (pellet.life <= 0.0f)
            continue;
        invalidateParticle(aquarium.screen, pellet);
        pellet.life = 0.0f;
        ++removed;
    }
    if (removed)
        logAquariumEvent("feeding cancelled", removed);
}

void clearFish(Aquarium &aquarium)
{
    aquarium.feedingFish = nullptr;
    cancelFeeding(aquarium);
    unsigned removed = 0;
    for (Fish &fish : aquarium.fish)
    {
        if (fish.state == SwimState::Hidden)
            continue;
        fish.state = SwimState::Hidden;
        lv_obj_add_flag(fish.obj, LV_OBJ_FLAG_HIDDEN);
        if (fish.nameObj)
            lv_obj_add_flag(fish.nameObj, LV_OBJ_FLAG_HIDDEN);
        ++removed;
    }
    aquarium.returnDelay = 1.1f;
    logAquariumEvent("fish cleared", removed);
}

void releaseFish(Aquarium &aquarium)
{
    for (Fish &fish : aquarium.fish)
    {
        if (fish.state != SwimState::Hidden)
            continue;
        spawnFish(aquarium, fish, false);
        logAquariumEvent("fish released", 1);
        return;
    }
    logAquariumEvent("fish released: tank full", 0);
}

// 打捞：只清理已经饿死的鱼，活鱼不受影响。
void salvageDead(Aquarium &aquarium)
{
    unsigned removed = 0;
    for (Fish &fish : aquarium.fish)
    {
        if (fish.state != SwimState::Dead)
            continue;
        fish.state = SwimState::Hidden;
        lv_obj_add_flag(fish.obj, LV_OBJ_FLAG_HIDDEN);
        if (fish.nameObj)
            lv_obj_add_flag(fish.nameObj, LV_OBJ_FLAG_HIDDEN);
        ++removed;
    }
    if (removed)
    {
        aquarium.returnDelay = 1.1f;
        aquarium.saveDirty = true;
    }
    logAquariumEvent("dead fish salvaged", removed);
}

void drawParticles(lv_event_t *event)
{
    const auto &aquarium = *static_cast<const Aquarium *>(lv_event_get_user_data(event));
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(event);
    lv_draw_rect_dsc_t style;
    lv_draw_rect_dsc_init(&style);
    style.radius = LV_RADIUS_CIRCLE;
    style.bg_color = lv_color_hex(0xffbb6a);
    for (const Particle &pellet : aquarium.food)
    {
        if (pellet.life <= 0.0f)
            continue;
        style.bg_opa = lroundf(240 * fminf(pellet.life, 1.0f));
        const lv_area_t area = particleArea(pellet, 0);
        lv_draw_rect(ctx, &style, &area);
    }

    style.bg_opa = LV_OPA_TRANSP;
    style.border_color = lv_color_hex(0xa8dcf0);
    style.border_width = 1;
    for (const Particle &bubble : aquarium.bubbles)
    {
        if (bubble.life <= 0.0f)
            continue;
        style.border_opa = lroundf(170 * fminf(bubble.life, 1.0f));
        const lv_area_t area = particleArea(bubble, 0);
        lv_draw_rect(ctx, &style, &area);
    }
}

void feedFish(Aquarium &aquarium)
{
    if (aquarium.feedingFish)
    {
        logAquariumEvent("feed ignored: already chasing", 0);
        return;
    }
    float x = randomBetween(78, DisplayWidth - 78);
    float nearest = 1000000.0f;
    for (Fish &fish : aquarium.fish)
    {
        if (fish.state != SwimState::Roaming)
            continue;
        const float distance = distanceSquared(fish.x - x, fish.y - 38);
        if (distance < nearest)
        {
            aquarium.feedingFish = &fish;
            nearest = distance;
        }
    }
    if (aquarium.feedingFish)
        x = bound(aquarium.feedingFish->x + randomBetween(-30, 30), 64, DisplayWidth - 64);
    for (size_t i = 0; i < FoodCount; ++i)
    {
        Particle &pellet = aquarium.food[i];
        if (pellet.life > 0.0f)
            invalidateParticle(aquarium.screen, pellet);
        pellet = {x + randomBetween(-15, 15), 8.0f - 7.0f * i, 6.6f, i % 2 ? 2 : 1};
        invalidateParticle(aquarium.screen, pellet);
    }
    logAquariumEvent(aquarium.feedingFish ? "food dropped; fish selected" : "food dropped; no roaming fish",
                     FoodCount);
}

void releaseBubbles(Aquarium &aquarium, size_t count)
{
    const float x = randomBetween(28, DisplayWidth - 28);
    for (Particle &bubble : aquarium.bubbles)
    {
        if (bubble.life > 0.0f)
            continue;
        bubble = {x + randomBetween(-24, 24), randomBetween(185, DisplayHeight - 6),
                  randomBetween(2.2f, 3.6f), 3 + static_cast<int>(esp_random() % 3)};
        invalidateParticle(aquarium.screen, bubble);
        if (--count == 0)
            break;
    }
}

Particle *moveParticles(Aquarium &aquarium, const AquariumInput &input, float dt)
{
    Particle *target = nullptr;
    for (Particle &pellet : aquarium.food)
    {
        if (pellet.life <= 0.0f)
            continue;
        invalidateParticle(aquarium.screen, pellet);
        pellet.life -= dt;
        pellet.x += input.currentX * 5 * dt;
        pellet.y += FoodFallSpeed * dt;
        // 任何一条鱼的嘴碰到鱼食都能吃掉，吃掉就长大一点。
        Fish *eater = nullptr;
        float bestDistance = 1.0e9f;
        for (Fish &fish : aquarium.fish)
        {
            if (fish.state == SwimState::Hidden || fish.state == SwimState::Escaping ||
                fish.state == SwimState::Dead)
                continue;
            if (fish.foodCooldown > 0.0f)
                continue; // 刚抢到过，冷却中不再张嘴
            const FishPose pose = visualPose(fish);
            const float reach = fish.width * (0.62f + 0.38f * fabsf(pose.facing)) *
                                copysignf(0.45f, pose.facing);
            const float mouthX = fish.x + cosf(pose.angle) * reach;
            const float mouthY = fish.y + sinf(pose.angle) * reach;
            const float distance = distanceSquared(pellet.x - mouthX, pellet.y - mouthY);
            if (distance <= 10.0f * 10.0f && distance < bestDistance)
            {
                bestDistance = distance;
                eater = &fish;
            }
        }
        if (eater)
        {
            pellet.life = 0.0f;
            eater->growth = fminf(MaxScale, eater->growth + GrowPerPellet);
            eater->foodCooldown = FoodCooldownSeconds;
            aquarium.saveDirty = true;
            logAquariumEvent("pellet eaten", 1);
        }
        if (pellet.life > 0.0f)
        {
            if (!target)
                target = &pellet;
            invalidateParticle(aquarium.screen, pellet);
        }
    }
    if (!target)
        aquarium.feedingFish = nullptr;

    for (Particle &bubble : aquarium.bubbles)
    {
        if (bubble.life <= 0.0f)
            continue;
        invalidateParticle(aquarium.screen, bubble);
        bubble.life -= dt;
        bubble.x += (input.currentX * 12.0f + sinf(bubble.y * 0.11f) * 9.0f) * dt;
        bubble.y -= (24.0f + 7.0f * bubble.radius) * dt;
        if (bubble.life > 0.0f)
            invalidateParticle(aquarium.screen, bubble);
    }
    return target;
}

void swim(lv_timer_t *tick)
{
    auto &aquarium = *static_cast<Aquarium *>(tick->user_data);
    const uint32_t now = lv_tick_get();
    const uint32_t elapsed = now - aquarium.lastTick;
    aquarium.lastTick = now;
    const float dt = fminf(elapsed * 0.001f, 0.055f);

    ++aquarium.frameCount;
    const uint32_t fpsWindow = now - aquarium.fpsMark;
    if (fpsWindow >= 1000)
    {
        aquarium.fps = static_cast<uint8_t>(aquarium.frameCount * 1000U / fpsWindow);
        aquarium.frameCount = 0;
        aquarium.fpsMark = now;
    }

    // bitmap scenes: pacing comes from the file header, static scenes skip
    if (isBitmapScene(SceneIndex(aquarium.scene)))
    {
        const SdSceneSpec *spec = sdSpecFor(SceneIndex(aquarium.scene));
        if (spec && spec->frames > 1)
        {
            aquarium.bgFrameTimer -= dt;
            if (aquarium.bgFrameTimer <= 0.0f)
            {
                aquarium.bgFrameTimer += spec->frameMs * 0.001f;
                aquarium.bgFrame = static_cast<uint8_t>((aquarium.bgFrame + 1) % spec->frames);
                showSdFrame(aquarium, SceneIndex(aquarium.scene), aquarium.bgFrame);
            }
        }
    }

    // 只在鱼群状态真的变了才写 NVS，且最多一分钟一次。
    if (aquarium.saveDirty && now - aquarium.lastSaveMs >= SaveMinIntervalMs)
    {
        aquarium.saveDirty = false;
        aquarium.lastSaveMs = now;
        saveSchool(aquarium);
    }

    const AquariumInput input = takeAquariumInput();

    // 网页下发的请求先执行，且优先于传感器事件
    if (requestClear)
    {
        requestClear = false;
        clearFish(aquarium);
    }
    if (requestStartle)
    {
        requestStartle = false;
        cancelFeeding(aquarium);
        startleFish(aquarium);
    }
    else if (requestFeed)
    {
        requestFeed = false;
        if (aquarium.returnDelay <= 0.0f)
            feedFish(aquarium);
    }
    if (requestRelease)
    {
        requestRelease = false;
        releaseFish(aquarium);
    }
    if (requestSalvage)
    {
        requestSalvage = false;
        salvageDead(aquarium);
    }
    if (requestScene >= 0)
    {
        const uint8_t next = static_cast<uint8_t>(requestScene);
        requestScene = -1;
        if (next < SceneCount)
        {
            aquarium.scene = static_cast<SceneId>(next);
            schoolPrefs.putUChar("scene", next);
            applySceneLayer(aquarium);
            // 场景铺满整个屏幕，必须整屏重绘，否则旧场景的像素会残留。
            lv_obj_invalidate(aquarium.screen);
            logAquariumEvent("scene switched", next);
        }
    }

    if (input.shake)
    {
        cancelFeeding(aquarium);
        startleFish(aquarium);
    }
    // input.feed 现在有两个来源：麦克风拍手，以及轻碰桌面。轻碰本身会让
    // input.moving 变真，所以这里不能再要求 !input.moving，否则投喂永远进不来。
    else if (input.feed && aquarium.returnDelay <= 0.0f)
        feedFish(aquarium);
    aquarium.nextBubbles -= dt;
    if (aquarium.nextBubbles <= 0.0f)
    {
        releaseBubbles(aquarium, 2U + esp_random() % 3U);
        aquarium.nextBubbles = randomBetween(2.6f, 5.4f);
    }
    const Particle *food = moveParticles(aquarium, input, dt);

    size_t count = 0;
    bool escaping = false;
    Fish *available = nullptr;
    for (Fish &fish : aquarium.fish)
    {
        // 所有鱼都能看到鱼食，全场一起抢；冷却中的鱼会自己把 food 置空。
        updateFish(aquarium, fish, input, food, dt);
        escaping |= fish.state == SwimState::Escaping;
        if (fish.state != SwimState::Hidden)
            ++count;
        else if (!available)
            available = &fish;
    }

    // The display must recover even if IMU samples keep feeding locked out.
    if (escaping)
        return;
    if (aquarium.returnDelay > 0.0f)
    {
        aquarium.returnDelay -= dt;
        return;
    }

    aquarium.nextArrival -= dt;
    if (available && (count == 0 || aquarium.nextArrival <= 0.0f))
    {
        // 空缸立刻补，前几条尽快填上，之后保持较高的补充概率。
        const float chance = count < 3 ? 1.0f : 0.80f;
        if (count == 0 || randomBetween(0, 1) < chance)
            spawnFish(aquarium, *available, false);
        aquarium.nextArrival = randomBetween(2.5f, 6.0f);
    }
}

} // namespace

bool startAquarium()
{
    aquarium.screen = lv_scr_act();
    lv_obj_remove_style_all(aquarium.screen);
    lv_obj_clear_flag(aquarium.screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(aquarium.screen, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(aquarium.screen, LV_OPA_COVER, LV_PART_MAIN);

    // A rotated rectangle's area is bounded by (width + height) squared / 2.
    constexpr size_t DrawBufferSize = (MaxSpriteSpan + 2) * (MaxSpriteSpan + 2) * 3 / 2;
    auto *buffer = static_cast<uint8_t *>(heap_caps_malloc(DrawBufferSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!buffer)
        buffer = static_cast<uint8_t *>(heap_caps_malloc(DrawBufferSize, MALLOC_CAP_8BIT));
    if (!buffer)
        return false;
    lv_timer_t *timer = lv_timer_create(swim, FramePeriodMs, &aquarium);
    if (!timer)
    {
        heap_caps_free(buffer);
        return false;
    }

    for (Fish &fish : aquarium.fish)
    {
        fish.drawBuffer = buffer;
        fish.obj = lv_obj_create(aquarium.screen);
        lv_obj_remove_style_all(fish.obj);
        lv_obj_clear_flag(fish.obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(fish.obj, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_event_cb(fish.obj, drawFish, LV_EVENT_DRAW_MAIN, &fish);
    }
    // 名字对象要后建，才能压在鱼的上层。
    for (Fish &fish : aquarium.fish)
    {
        fish.nameObj = lv_img_create(aquarium.screen);
        lv_obj_clear_flag(fish.nameObj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_img_recolor(fish.nameObj, lv_color_white(), 0);
        lv_obj_set_style_img_recolor_opa(fish.nameObj, LV_OPA_COVER, 0);
        lv_obj_add_flag(fish.nameObj, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_event_cb(aquarium.screen, drawScenery, LV_EVENT_DRAW_MAIN, &aquarium);
    lv_obj_add_event_cb(aquarium.screen, drawParticles, LV_EVENT_DRAW_POST, &aquarium);
    initPlants(aquarium);
    if (!buildBitmapBackground(aquarium))
        logAquariumEvent("bitmap background alloc failed", 0);
    aquarium.lastStyle = esp_random() % FishStyleCount;
    aquarium.nextArrival = randomBetween(5.0f, 9.0f);
    aquarium.nextBubbles = randomBetween(1.5f, 3.0f);
    aquarium.saveDirty = false;
    aquarium.lastSaveMs = 0;

    schoolPrefs.begin("fishaq", false);

    const uint8_t savedScene = schoolPrefs.getUChar("scene", 0);
    aquarium.scene = savedScene < SceneCount ? static_cast<SceneId>(savedScene) : SceneId::Seaweed;
    applySceneLayer(aquarium);

    if (loadSchool(aquarium))
        logAquariumEvent("school restored", 1);
    else
        spawnFish(aquarium, aquarium.fish[0], true);

    aquarium.lastTick = lv_tick_get();
    aquarium.fpsMark = aquarium.lastTick;
    return true;
}

void aquariumFeed()
{
    requestFeed = true;
}

void aquariumStartle()
{
    requestStartle = true;
}

void aquariumClear()
{
    requestClear = true;
}

void aquariumRelease()
{
    requestRelease = true;
}

void aquariumSalvage()
{
    requestSalvage = true;
}

void aquariumSetScene(uint8_t value)
{
    requestScene = static_cast<int8_t>(value);
}

// 测试用：把一条活鱼直接推到濒死边缘，6 秒后饿死，方便立刻看到翻肚效果。
void aquariumStarveOne()
{
    for (Fish &fish : aquarium.fish)
    {
        if (fish.state != SwimState::Roaming && fish.state != SwimState::Entering)
            continue;
        fish.growth = StarveScale;
        fish.starveTime = StarveLingerSeconds - 6.0f;
        logAquariumEvent("debug starve", 1);
        return;
    }
}

AquariumStats aquariumStats()
{
    AquariumStats stats{};
    for (const Fish &fish : aquarium.fish)
    {
        if (fish.state == SwimState::Hidden)
            continue;
        if (fish.state == SwimState::Dead)
        {
            ++stats.deadFish;
            continue;
        }
        ++stats.fishVisible;
        if (stats.grownCount < AquariumMaxFish)
        {
            const float t = (fish.growth - StarveScale) / (MaxScale - StarveScale);
            stats.grown[stats.grownCount++] =
                static_cast<uint8_t>(bound(t, 0.0f, 1.0f) * 100.0f);
        }
    }
    for (const Particle &pellet : aquarium.food)
    {
        if (pellet.life > 0.0f)
            ++stats.foodPellets;
    }
    for (const Particle &bubble : aquarium.bubbles)
    {
        if (bubble.life > 0.0f)
            ++stats.bubbles;
    }
    stats.feeding = aquarium.feedingFish != nullptr;
    stats.fps = aquarium.fps;
    stats.scene = static_cast<uint8_t>(aquarium.scene);
    return stats;
}
