#ifndef NIC_INTERNAL_H
#define NIC_INTERNAL_H

#include "./nic.h"

bool nic_dma_range_valid(const NicDevice_t *device, uint64_t address, uint64_t length);
bool nic_dma_read(NicDevice_t *device, uint64_t address, void *destination, uint64_t length);
bool nic_dma_write(NicDevice_t *device, uint64_t address, const void *source, uint64_t length);
bool nic_ring_valid(const NicDevice_t *device, uint64_t base, uint32_t count);
uint64_t nic_interrupt_valid_mask(void);
bool nic_request_cause_locked(
    NicDevice_t *device,
    uint64_t cause_bits,
    InterruptController_t **controller
);
bool nic_interrupt_transition_locked(
    NicDevice_t *device,
    bool was_active,
    InterruptController_t **controller
);
void nic_cancel_throttle_locked(NicDevice_t *device);
void nic_reset_locked(NicDevice_t *device);
void nic_process_tx(NicDevice_t *device);

#endif
