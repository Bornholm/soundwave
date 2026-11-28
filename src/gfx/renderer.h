#pragma once

#include "gfx/adaptive.h"
#include "gfx/gpu.h"
#include "gfx/hud.h"
#include "gfx/mesh.h"
#include "gfx/theme.h"
#include "sim/content.h"
#include "sim/track.h"

#include <glm/glm.hpp>

#include <vector>

namespace gfx {

constexpr int kFramesInFlight = 2;
constexpr int kBloomLevels = 6;
constexpr int kMaxShips = 8;
constexpr int kMaxMissileDraws = 24;
constexpr int kMaxFx = 48;
constexpr int kMaxFlyers = 48;

// Image dans laquelle la dernière passe écrit : une image de la swapchain ou
// la cible hors écran du mode capture.
struct FrameTarget {
    VkImageView view = VK_NULL_HANDLE;
    VkExtent2D extent{};        // taille physique de l'image
    VkExtent2D logicalExtent{}; // taille vue par le jeu, après rotation
    int rotation = 0;
};

struct ShipDraw {
    glm::mat4 model{1.0f};
    // Plan de la piste sous le vaisseau, pour son reflet.
    glm::vec3 planePoint{0.0f};
    glm::vec3 planeNormal{0.0f, 1.0f, 0.0f};
    glm::vec4 trim{1.0f};   // rgb couleur des liserés, a intensité
    glm::vec4 engine{1.0f}; // rgb couleur des réacteurs, a intensité
    glm::vec4 glow{0.0f};   // rgb lumière de rythme sur le dos, a intensité
    float shield = 0.0f;    // intensité de la bulle du bouclier, 0 pour aucune
    int variant = 0;        // modèle de vaisseau
};

// Objet volant du décor.
struct FlyerDraw {
    glm::mat4 model{1.0f};
    glm::vec4 trim{1.0f};  // rgb couleur des liserés, a intensité
    glm::vec4 light{1.0f}; // rgb couleur des feux, a intensité
    int kind = 0;          // voir buildFlyer
};

// Orbe lumineux, dessiné en additif.
struct FxDraw {
    glm::mat4 model{1.0f}; // sphère de rayon 1 à placer et dimensionner
    glm::vec4 color{1.0f}; // rgb teinte, a intensité
};

struct MissileDraw {
    glm::mat4 model{1.0f};
    glm::vec4 flame{1.0f, 0.2f, 0.8f, 14.0f}; // rgb teinte de la flamme, a intensité
    float flameScale = 0.35f;                  // longueur de la flamme ; 0 pour aucune
    glm::vec3 planePoint{0.0f};
    glm::vec3 planeNormal{0.0f, 1.0f, 0.0f};
};

// Tout ce que le rendu doit savoir d'une image. Rempli par le jeu.
// Météo : des particules qui remplissent un cube centré sur la caméra et s'y
// replient, étirées en traînées selon leur vitesse par rapport à la caméra.
struct WeatherDraw {
    int count = 0;               // particules dessinées, 0 pour aucune
    glm::vec3 velocity{0.0f};    // vitesse des particules, en m/s
    float box = 120.0f;          // côté du cube, en mètres
    glm::vec3 color{1.0f};       // teinte multipliée par l'intensité
    float width = 0.06f;         // largeur d'une particule, en mètres
    float exposure = 1.0f / 45;  // longueur des traînées : vitesse relative × exposition
};

struct FrameParams {
    int slot = 0; // indice de frame en vol
    float time = 0.0f;
    float speed = 0.0f;
    // Distance du joueur le long de la piste : seuls les tronçons proches
    // sont dessinés.
    float trackDist = 0.0f;
    float bands[8] = {}; // niveaux de la musique par bande de fréquences, de 0 à 1
    float pulse = 0.0f; // battement de la musique, 1 sur le temps puis retombe
    glm::vec3 camPos{0.0f};
    glm::vec3 camTarget{0.0f, 0.0f, -1.0f};
    glm::vec3 camUp{0.0f, 1.0f, 0.0f};
    float fovY = 1.2f;
    // Plan de la piste sous la caméra, pour le reflet de la ville et du ciel.
    glm::vec3 planePoint{0.0f};
    glm::vec3 planeNormal{0.0f, 1.0f, 0.0f};
    int shipCount = 0;
    ShipDraw ships[kMaxShips];
    // Fantôme du meilleur temps, dessiné en hologramme de la couleur de
    // ghost.trim, avec l'intensité ghostLevel : 0 pour ne pas le dessiner.
    ShipDraw ghost;
    float ghostLevel = 0.0f;
    int missileCount = 0;
    MissileDraw missiles[kMaxMissileDraws];
    // Orbes lumineux : explosions, ondes de choc, halos des projectiles.
    // Ce qui vole dans le décor : circulation aérienne, créatures, drones.
    int flyerCount = 0;
    FlyerDraw flyers[kMaxFlyers];
    int fxCount = 0;
    FxDraw fx[kMaxFx];
    WeatherDraw weather;
    glm::vec3 camVelocity{0.0f}; // vitesse de la caméra, pour étirer les particules
    // Effets du ciel : x force de l'aurore, y éclair de 0 à 1, z azimut de
    // l'éclair en radians, w graine de sa forme.
    glm::vec4 skyFx{0.0f};
    // Interface de l'image, facultative.
    const HudBatch* hud = nullptr;
};

// Matrice vue-projection de la caméra d'une image, pour placer dans
// l'interface des éléments attachés à des objets de la scène.
glm::mat4 viewProjection(const FrameParams& params, float aspect);

struct RenderSettings {
    float renderScale = 1.0f; // échelle de la 3D par rapport à la sortie
    float bloomStrength = 0.11f;
    float bloomThreshold = 0.9f;
    float exposure = 1.0f;
    bool reflections = true;
    bool bloom = true;
    int msaa = 4;                   // 4 ou 2 échantillons par pixel
    int bloomLevels = kBloomLevels; // moins de niveaux : halo plus étroit, moins cher
    float viewDistance = 1.0f;      // part de la distance de vue dessinée
};

// Niveaux de qualité proposés dans les options : 0 basse, 1 moyenne, 2 haute.
// Les valeurs de base viennent de la ligne de commande.
RenderSettings qualitySettings(int quality, const RenderSettings& base);

enum class Material { Road, Neon, Building, Ship, Sky, Trail, Weather, Count };

// Temps GPU de chaque passe, mesurés par des horodatages dans la commande.
// Les budgets du plan se vérifient avec ces chiffres, pas à l'estime.
struct GpuStats {
    static constexpr int kPasses = 4; // reflet, scène, bloom, composition
    double sumMs[kPasses] = {};
    double lastMs[kPasses] = {};
    uint64_t samples = 0;

    double averageMs(int pass) const { return samples ? sumMs[pass] / samples : 0.0; }
    double averageTotalMs() const {
        double total = 0.0;
        for (int i = 0; i < kPasses; i++) total += averageMs(i);
        return total;
    }
    double lastTotalMs() const {
        double total = 0.0;
        for (double ms : lastMs) total += ms;
        return total;
    }
};

struct Renderer {
    Gpu* gpu = nullptr;
    RenderSettings settings;

    VkFormat outputFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D sceneExtent{};
    VkSampleCountFlagBits sceneSamples[2] = {VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_4_BIT};
    int sceneMsaa = 0; // variante de MSAA des cibles actuelles : 0 pour 4x, 1 pour 2x

    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout globalsLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout texturesLayout = VK_NULL_HANDLE;
    VkPipelineLayout sceneLayout = VK_NULL_HANDLE;
    VkPipelineLayout postLayout = VK_NULL_HANDLE;
    VkDescriptorPool staticPool = VK_NULL_HANDLE;
    VkDescriptorPool targetPool = VK_NULL_HANDLE;

    // Trois variantes par matériau : scène en MSAA 4x ou 2x, reflet sans MSAA.
    // Formats retenus pour ce GPU, voir init.
    VkFormat hdrFormat = VK_FORMAT_UNDEFINED;
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;

    // Passes de rendu, et un framebuffer par cible. bloomUp relit le niveau
    // qu'il complète, bloomDown l'écrase : même framebuffer, deux passes.
    VkRenderPass reflectionPass = VK_NULL_HANDLE;
    VkRenderPass scenePass[2]{}; // MSAA 4x, MSAA 2x
    VkRenderPass bloomDownPass = VK_NULL_HANDLE;
    VkRenderPass bloomUpPass = VK_NULL_HANDLE;
    VkRenderPass outputPass = VK_NULL_HANDLE;
    VkFramebuffer reflectionFramebuffer = VK_NULL_HANDLE;
    VkFramebuffer sceneFramebuffer = VK_NULL_HANDLE;
    VkFramebuffer bloomFramebuffer[kBloomLevels]{};
    // Framebuffers des images de sortie, créés à la première utilisation.
    struct OutputFramebuffer {
        VkImageView view;
        VkExtent2D extent;
        VkFramebuffer framebuffer;
    };
    std::vector<OutputFramebuffer> outputs;

    VkPipeline scenePipelines[2][static_cast<int>(Material::Count)]{};
    VkPipeline reflectionPipelines[static_cast<int>(Material::Count)]{};
    VkPipeline bloomDownPipeline = VK_NULL_HANDLE;
    VkPipeline bloomUpPipeline = VK_NULL_HANDLE;
    VkPipeline compositePipeline = VK_NULL_HANDLE;

    Buffer globalsBuffer[kFramesInFlight];
    VkDescriptorSet globalsSet[kFramesInFlight]{};
    uint32_t globalsStride = 0;

    Image reflectionColor, reflectionDepth;
    Image msaaColor, msaaDepth;
    Image sceneColor;
    Image bloom[kBloomLevels];
    VkDescriptorSet reflectionSet = VK_NULL_HANDLE;
    VkDescriptorSet sceneSet = VK_NULL_HANDLE;
    VkDescriptorSet bloomSet[kBloomLevels]{};
    VkDescriptorSet compositeSet = VK_NULL_HANDLE;

    // Maillages du circuit chargé, puis ceux qui ne changent jamais.
    Mesh road, rails, gates, features, city;
    Mesh ships[sim::kShipCount], trails[sim::kShipCount];
    Mesh shield, missile, orb, flyerMeshes[3], weather;
    Theme theme = themeFor(0);
    int loadedTrack = -1;
    float trackLead = 0.0f; // piste construite avant la ligne de départ

    FontAtlas fonts;
    Image fontTexture;
    VkDescriptorSet fontSet = VK_NULL_HANDLE;
    VkPipeline hudPipeline = VK_NULL_HANDLE;
    Buffer hudBuffer[kFramesInFlight];
    static constexpr uint32_t kMaxHudVertices = 24000;

    // Horodatages : un groupe de requêtes par frame en vol.
    static constexpr uint32_t kTimestamps = GpuStats::kPasses + 1;
    VkQueryPool queryPool = VK_NULL_HANDLE;
    bool queryPending[kFramesInFlight] = {};
    GpuStats stats;

    void init(Gpu& gpu, VkFormat outputFormat);
    // Construit la géométrie d'un circuit et adopte son thème. Bloque le temps
    // de générer les maillages, donc à appeler entre deux courses.
    // themeId choisit le décor ; serial identifie la piste chargée.
    void loadTrack(const sim::Track& track, int themeId, int serial);
    void shutdown();
    // À appeler avant de détruire les images de sortie, la swapchain par
    // exemple : leurs framebuffers ne doivent pas leur survivre.
    void releaseOutputs();

    // La cible doit être en disposition COLOR_ATTACHMENT_OPTIMAL.
    void draw(VkCommandBuffer cmd, const FrameTarget& target, const FrameParams& params);

  private:
    void createTargets(VkExtent2D extent, int msaaVariant);
    void destroyTargets();
    VkFramebuffer outputFramebuffer(const FrameTarget& target);
    void drawWorld(VkCommandBuffer cmd, const FrameParams& params, bool reflection);
    void collectStats(int slot);
    void drawBloom(VkCommandBuffer cmd);
};

} // namespace gfx
