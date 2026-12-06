#include "../kitvr_layer.cpp"

#include <chrono>

namespace {
std::mutex testMutex;
std::condition_variable testWake;
bool invalidating = false;
bool proceed = false;

VKAPI_ATTR VkResult VKAPI_CALL waitForCopy(VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) {
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL blockInvalidation(VkDevice, uint32_t, const VkMappedMemoryRange*) {
    std::unique_lock<std::mutex> lock(testMutex);
    invalidating = true;
    testWake.notify_one();
    testWake.wait(lock, [] { return proceed; });
    return VK_SUCCESS;
}
}

int main() {
    const std::string name = "kitvr-readback-release-test-" + std::to_string(getpid());
    if (setenv("KITVR_STEAMVR_SHM", name.c_str(), 1) != 0 ||
        setenv("KITVR_STEAMVR_SHM_DIR", "/dev/shm", 1) != 0) return 1;
    DeviceData device;
    device.waitForFences = waitForCopy;
    device.invalidate = blockInvalidation;
    Capture capture;
    capture.device = &device;
    capture.extent = {1, 1};
    uint8_t pixels[4]{};
    capture.slots[0].mapped = pixels;
    capture.slots[0].coherent = false;
    capture.slots[0].busy = true;
    std::atomic<bool> imageCopying{true};
    capture.pending.push_back({0, VK_NULL_HANDLE, &imageCopying});

    std::thread worker(publishWorker, &capture);
    bool entered = false;
    bool released = false;
    {
        std::unique_lock<std::mutex> lock(testMutex);
        entered = testWake.wait_for(lock, std::chrono::seconds(2), [] { return invalidating; });
        released = !imageCopying.load();
        proceed = true;
    }
    testWake.notify_one();
    {
        std::lock_guard<std::mutex> lock(capture.mutex);
        capture.stopping = true;
    }
    capture.wake.notify_one();
    worker.join();
    const std::string path = "/dev/shm/" + name;
    if (unlink(path.c_str()) != 0 && errno != ENOENT) return 1;
    if (!entered || !released) {
        std::fprintf(stderr, "image was not released before readback processing\n");
        return 1;
    }
    return 0;
}
