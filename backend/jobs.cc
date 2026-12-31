// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "device.h"

namespace adreno {

uint64_t Jobs::Unfinished::newest(const Users &users) const {
    uint64_t newest = 0;
    for (const Queue *queue : jobs.busy) {
        const auto after = std::ranges::upper_bound(queue->jobs, users.last, {}, &Queue::Job::number);
        if (after != queue->jobs.begin()) newest = std::max(newest, after[-1].number);
    }
    return newest > users.since ? newest : 0;
}

void Jobs::add(Queue *queue, uint64_t value) {
    std::lock_guard lock(mutex);
    prune();
    if (queue->jobs.empty()) busy.push_back(queue);
    queue->jobs.push_back({value, newest() + 1});
    added.store(queue->jobs.back().number, std::memory_order_release);
}

// Queues finish in any order: one may wait for an event while the others go on.
void Jobs::prune() {
    std::erase_if(busy, [this](Queue *queue) {
        const uint64_t done = kernel::lost() ? UINT64_MAX : completed(queue);
        for (; !queue->jobs.empty() && queue->jobs.front().value <= done; finished++)
            queue->jobs.pop_front();
        if (!queue->jobs.empty())
            return false;
        if (queue->closed)
            drop(queue);
        return true;
    });
}

Queue *Jobs::open(tu_device *device) {
    auto *queue = new Queue{};
    if (kernel::call(GpuMethodQueueCreate, nullptr, 0, &queue->kernel, sizeof(queue->kernel)) != KERN_SUCCESS) {
        {
            std::lock_guard lock(mutex);
            prune();
        }
        if (kernel::call(GpuMethodQueueCreate, nullptr, 0, &queue->kernel, sizeof(queue->kernel)) != KERN_SUCCESS) {
            delete queue;
            return nullptr;
        }
    }
    const VkDeviceQueueCreateInfo info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1};
    std::lock_guard lock(mutex);
    if (tu_queue_init(device, &queue->tu, TU_QUEUE_GFX, VK_QUEUE_GLOBAL_PRIORITY_MEDIUM, 0, &info, nullptr) != VK_SUCCESS) {
        kernel::call(GpuMethodClose, GpuHandle{queue->kernel.handle});
        delete queue;
        return nullptr;
    }
    return queue;
}

void Jobs::close(Queue *queue) {
    std::lock_guard lock(mutex);
    queue->closed = true;
    if (queue->jobs.empty())
        drop(queue);
    else
        prune();
}

void Jobs::drop(Queue *queue) {
    tu_queue_finish(&queue->tu);
    kernel::call(GpuMethodClose, GpuHandle{queue->kernel.handle});
    delete queue;
}

}  // namespace adreno
