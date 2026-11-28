// Recon shader test harness: runs CDVR's recon compute passes (SPIR-V from dxc) on lavapipe.
// usage: rh <spvdir> <framesdir> <nframes> <mode: new|old>
// each frame dir <framesdir>/fNNN: meta.txt "dw dh mw mh outW outH tx ty", color.bin (dw*dh*4 f32), depth.bin (dw*dh f32),
// c0.bin c1.bin (constants per eye). Writes out0.bin out1.bin (outW*outH*4 f32) and keymap0.bin.
#include <vulkan/vulkan.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>

#define CK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s failed %d (line %d)\n", #x, r_, __LINE__); exit(1); } } while (0)

static std::vector<char> ReadFile(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) { fprintf(stderr, "missing %s\n", p.c_str()); exit(1); }
    return std::vector<char>((std::istreambuf_iterator<char>(f)), {});
}
static void WriteFile(const std::string& p, const void* d, size_t n) { std::ofstream f(p, std::ios::binary); f.write((const char*)d, n); }

VkDevice dev; VkPhysicalDevice phys; VkQueue q; uint32_t qf = 0; VkCommandPool pool;
uint32_t MemType(uint32_t bits, VkMemoryPropertyFlags fl) {
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & fl) == fl) return i;
    exit(2);
}
struct Img { VkImage img; VkDeviceMemory mem; VkImageView view; uint32_t w, h; VkFormat fmt; uint32_t px; };
struct Buf { VkBuffer b; VkDeviceMemory mem; void* map; size_t size; };
Buf MkBuf(size_t size, VkBufferUsageFlags u) {
    Buf b{}; b.size = size;
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; ci.size = size; ci.usage = u;
    CK(vkCreateBuffer(dev, &ci, nullptr, &b.b));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, b.b, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = mr.size;
    ai.memoryTypeIndex = MemType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CK(vkAllocateMemory(dev, &ai, nullptr, &b.mem)); CK(vkBindBufferMemory(dev, b.b, b.mem, 0));
    CK(vkMapMemory(dev, b.mem, 0, size, 0, &b.map));
    return b;
}
Img MkImg(uint32_t w, uint32_t h, VkFormat fmt, uint32_t px) {
    Img i{}; i.w = w; i.h = h; i.fmt = fmt; i.px = px;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = fmt; ci.extent = {w, h, 1}; ci.mipLevels = 1; ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    CK(vkCreateImage(dev, &ci, nullptr, &i.img));
    VkMemoryRequirements mr; vkGetImageMemoryRequirements(dev, i.img, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = mr.size;
    ai.memoryTypeIndex = MemType(mr.memoryTypeBits, 0);
    CK(vkAllocateMemory(dev, &ai, nullptr, &i.mem)); CK(vkBindImageMemory(dev, i.img, i.mem, 0));
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO}; vi.image = i.img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = fmt; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    CK(vkCreateImageView(dev, &vi, nullptr, &i.view));
    return i;
}
VkCommandBuffer Begin() {
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ai.commandPool = pool; ai.commandBufferCount = 1;
    VkCommandBuffer cb; CK(vkAllocateCommandBuffers(dev, &ai, &cb));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; CK(vkBeginCommandBuffer(cb, &bi));
    return cb;
}
void End(VkCommandBuffer cb) {
    CK(vkEndCommandBuffer(cb));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &cb;
    CK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE)); CK(vkQueueWaitIdle(q));
    vkFreeCommandBuffers(dev, pool, 1, &cb);
}
void Barrier(VkCommandBuffer cb) {
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
}
void ToGeneral(VkCommandBuffer cb, Img& i) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_GENERAL; b.image = i.img;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}; b.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}
void Upload(Img& i, const void* data) {
    size_t n = (size_t)i.w * i.h * i.px;
    Buf b = MkBuf(n, VK_BUFFER_USAGE_TRANSFER_SRC_BIT); memcpy(b.map, data, n);
    VkCommandBuffer cb = Begin();
    VkBufferImageCopy r{}; r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.imageExtent = {i.w, i.h, 1};
    vkCmdCopyBufferToImage(cb, b.b, i.img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    End(cb);
    vkDestroyBuffer(dev, b.b, nullptr); vkFreeMemory(dev, b.mem, nullptr);
}
std::vector<char> Download(Img& i) {
    size_t n = (size_t)i.w * i.h * i.px;
    Buf b = MkBuf(n, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkCommandBuffer cb = Begin();
    VkBufferImageCopy r{}; r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; r.imageExtent = {i.w, i.h, 1};
    vkCmdCopyImageToBuffer(cb, i.img, VK_IMAGE_LAYOUT_GENERAL, b.b, 1, &r);
    End(cb);
    std::vector<char> out((char*)b.map, (char*)b.map + n);
    vkDestroyBuffer(dev, b.b, nullptr); vkFreeMemory(dev, b.mem, nullptr);
    return out;
}

int main(int argc, char** argv) {
    if (argc < 5) { fprintf(stderr, "usage\n"); return 1; }
    std::string spv = argv[1], fd = argv[2]; int nf = atoi(argv[3]); bool old = std::string(argv[4]) == "old";
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ici.pApplicationInfo = &app;
    VkInstance inst; CK(vkCreateInstance(&ici, nullptr, &inst));
    uint32_t n = 1; CK(vkEnumeratePhysicalDevices(inst, &n, &phys));
    float pr = 1; VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qi.queueFamilyIndex = 0; qi.queueCount = 1; qi.pQueuePriorities = &pr;
    VkPhysicalDeviceFeatures feat{}; feat.shaderStorageImageReadWithoutFormat = VK_TRUE; feat.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qi; dci.pEnabledFeatures = &feat;
    CK(vkCreateDevice(phys, &dci, nullptr, &dev));
    vkGetDeviceQueue(dev, 0, 0, &q);
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pci.queueFamilyIndex = 0;
    CK(vkCreateCommandPool(dev, &pci, nullptr, &pool));

    // layout: b0 -> 0, t0..2 -> 10..12, u0..6 -> 20..26, s0 -> 30
    std::vector<VkDescriptorSetLayoutBinding> bs;
    bs.push_back({0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
    for (int i = 0; i < 3; ++i) bs.push_back({(uint32_t)(10 + i), VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
    for (int i = 0; i < 7; ++i) bs.push_back({(uint32_t)(20 + i), VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
    bs.push_back({30, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; lci.bindingCount = (uint32_t)bs.size(); lci.pBindings = bs.data();
    VkDescriptorSetLayout dsl; CK(vkCreateDescriptorSetLayout(dev, &lci, nullptr, &dsl));
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; plci.setLayoutCount = 1; plci.pSetLayouts = &dsl;
    VkPipelineLayout pl; CK(vkCreatePipelineLayout(dev, &plci, nullptr, &pl));
    auto MkPipe = [&](const char* entry) {
        auto code = ReadFile(spv + "/" + entry + ".spv");
        VkShaderModuleCreateInfo sci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; sci.codeSize = code.size(); sci.pCode = (const uint32_t*)code.data();
        VkShaderModule sm; CK(vkCreateShaderModule(dev, &sci, nullptr, &sm));
        VkComputePipelineCreateInfo cpi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cpi.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, sm, entry, nullptr};
        cpi.layout = pl;
        VkPipeline p; CK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, nullptr, &p));
        return p;
    };
    VkPipeline pClear = MkPipe("Clear"), pFwd = MkPipe("Forward"), pRes = MkPipe("Resolve");
    VkPipeline pTiles = old ? VK_NULL_HANDLE : MkPipe("Tiles"), pBlend = old ? VK_NULL_HANDLE : MkPipe("Blend");
    VkSamplerCreateInfo smi{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO}; smi.magFilter = smi.minFilter = VK_FILTER_LINEAR;
    smi.addressModeU = smi.addressModeV = smi.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; smi.maxLod = 0;
    VkSampler samp; CK(vkCreateSampler(dev, &smi, nullptr, &samp));
    VkDescriptorPoolSize ps[4] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 4}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 12}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 28}, {VK_DESCRIPTOR_TYPE_SAMPLER, 4}};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dpci.maxSets = 4; dpci.poolSizeCount = 4; dpci.pPoolSizes = ps;
    dpci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    VkDescriptorPool dp; CK(vkCreateDescriptorPool(dev, &dpci, nullptr, &dp));

    Img tileA[2][2], tileB[2]; bool tilesMade = false; int tileCur = 0; long tileFrames = 0;
    unsigned ptx = 0, pty = 0;
    for (int fi = 0; fi < nf; ++fi) {
        char dn[512]; snprintf(dn, sizeof(dn), "%s/f%03d", fd.c_str(), fi);
        std::string d = dn;
        unsigned dw, dh, mw, mh, ow, oh, tx, ty;
        { FILE* f = fopen((d + "/meta.txt").c_str(), "r"); if (!f) { fprintf(stderr, "no meta %s\n", dn); return 1; }
          if (fscanf(f, "%u %u %u %u %u %u %u %u", &dw, &dh, &mw, &mh, &ow, &oh, &tx, &ty) != 8) return 1; fclose(f); }
        Img color = MkImg(dw, dh, VK_FORMAT_R32G32B32A32_SFLOAT, 16), depth = MkImg(dw, dh, VK_FORMAT_R32_SFLOAT, 4);
        Img map[2] = {MkImg(mw, mh, VK_FORMAT_R32_UINT, 4), MkImg(mw, mh, VK_FORMAT_R32_UINT, 4)};
        Img out[2] = {MkImg(ow, oh, VK_FORMAT_R32G32B32A32_SFLOAT, 16), MkImg(ow, oh, VK_FORMAT_R32G32B32A32_SFLOAT, 16)};
        Img tmp[2] = {MkImg(ow, oh, VK_FORMAT_R32G32B32A32_SFLOAT, 16), MkImg(ow, oh, VK_FORMAT_R32G32B32A32_SFLOAT, 16)};
        if (!old && (!tilesMade || ptx != tx || pty != ty)) {
            VkCommandBuffer cb = Begin();
            for (int e = 0; e < 2; ++e) {
                for (int b = 0; b < 2; ++b) { tileA[e][b] = MkImg(tx, ty, VK_FORMAT_R32G32B32A32_SFLOAT, 16); ToGeneral(cb, tileA[e][b]); }
                tileB[e] = MkImg(tx, ty, VK_FORMAT_R32G32B32A32_SFLOAT, 16); ToGeneral(cb, tileB[e]);
            }
            End(cb);
            tilesMade = true; ptx = tx; pty = ty; tileFrames = 0;
        }
        {
            VkCommandBuffer cb = Begin();
            for (Img* i : {&color, &depth, &map[0], &map[1], &out[0], &out[1], &tmp[0], &tmp[1]}) ToGeneral(cb, *i);
            End(cb);
        }
        auto cdata = ReadFile(d + "/color.bin"); auto ddata = ReadFile(d + "/depth.bin");
        Upload(color, cdata.data()); Upload(depth, ddata.data());
        std::vector<char> cst[2] = {ReadFile(d + "/c0.bin"), ReadFile(d + "/c1.bin")};
        // misc4.w (history valid) and misc4.z frame are set here like warp.cpp
        const int tc = tileCur, tp = tc ^ 1;
        Buf ub[2];
        for (int k = 0; k < 2; ++k) {
            ub[k] = MkBuf(1024, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
            memset(ub[k].map, 0, 1024);
            memcpy(ub[k].map, cst[k].data(), cst[k].size());
            if (getenv("RDEBUG")) ((float*)((char*)ub[k].map + 288))[1] = 1.f;
            if (getenv("RBLEND")) ((float*)((char*)ub[k].map + 288))[2] = (float)atof(getenv("RBLEND"));
            if (!old && cst[k].size() >= 336) { float* m4 = (float*)((char*)ub[k].map + 320); m4[2] = (float)fi; m4[3] = tileFrames > 0 ? 1.f : 0.f; }
        }
        VkDescriptorSet ds[2];
        for (int k = 0; k < 2; ++k) {
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; ai.descriptorPool = dp; ai.descriptorSetCount = 1; ai.pSetLayouts = &dsl;
            CK(vkAllocateDescriptorSets(dev, &ai, &ds[k]));
            std::vector<VkWriteDescriptorSet> w; std::vector<VkDescriptorImageInfo> ii(16); int iu = 0;
            VkDescriptorBufferInfo bi{ub[k].b, 0, 1024};
            VkWriteDescriptorSet wb{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; wb.dstSet = ds[k]; wb.dstBinding = 0; wb.descriptorCount = 1;
            wb.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; wb.pBufferInfo = &bi; w.push_back(wb);
            auto img = [&](uint32_t binding, Img& im, VkDescriptorType t) {
                ii[iu] = {VK_NULL_HANDLE, im.view, VK_IMAGE_LAYOUT_GENERAL};
                VkWriteDescriptorSet x{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; x.dstSet = ds[k]; x.dstBinding = binding; x.descriptorCount = 1;
                x.descriptorType = t; x.pImageInfo = &ii[iu++]; w.push_back(x);
            };
            const auto S = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, U = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            img(10, color, S); img(11, depth, S); img(12, tmp[k], S);
            img(20, map[0], U); img(21, map[1], U);
            if (old) { img(22, out[k], U); img(23, tmp[k], U); img(24, tmp[k], U); img(25, tmp[k], U); img(26, tmp[k], U); }
            else { img(22, tmp[k], U); img(23, out[k], U); img(24, tileA[k][tc], U); img(25, tileB[k], U); img(26, tileA[k][tp], U); }
            ii[iu] = {samp, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL};
            VkWriteDescriptorSet xs{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; xs.dstSet = ds[k]; xs.dstBinding = 30; xs.descriptorCount = 1;
            xs.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER; xs.pImageInfo = &ii[iu++]; w.push_back(xs);
            vkUpdateDescriptorSets(dev, (uint32_t)w.size(), w.data(), 0, nullptr);
        }
        VkCommandBuffer cb = Begin();
        auto bind = [&](VkPipeline p, int k) { vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p); vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds[k], 0, nullptr); };
        bind(pClear, 0); vkCmdDispatch(cb, (mw + 15) / 16, (mh + 15) / 16, 1); Barrier(cb);
        bind(pFwd, 0); vkCmdDispatch(cb, (dw + 15) / 16, old ? (dh + 15) / 16 : (dh + 7) / 8, 1); Barrier(cb);
        for (int k = 0; k < 2; ++k) {
            if (old) { bind(pRes, k); vkCmdDispatch(cb, (ow + 15) / 16, (oh + 15) / 16, 1); Barrier(cb); continue; }
            bind(pTiles, k); vkCmdDispatch(cb, tx, ty, 1); Barrier(cb);
            bind(pRes, k); vkCmdDispatch(cb, (ow + 15) / 16, (oh + 7) / 8, 1); Barrier(cb);
            bind(pBlend, k); vkCmdDispatch(cb, (ow + 15) / 16, (oh + 7) / 8, 1); Barrier(cb);
        }
        End(cb);
        tileCur = tp; ++tileFrames;
        for (int k = 0; k < 2; ++k) { auto o = Download(out[k]); WriteFile(d + "/out" + std::to_string(k) + ".bin", o.data(), o.size()); }
        auto km = Download(map[0]); WriteFile(d + "/keymap0.bin", km.data(), km.size());
        if (!old) { auto ta = Download(tileA[0][tc]); WriteFile(d + "/tileA0.bin", ta.data(), ta.size()); }
        vkFreeDescriptorSets(dev, dp, 2, ds);
        // (leaks per frame are fine for a test)
    }
    printf("ok %d frames\n", nf);
    return 0;
}
