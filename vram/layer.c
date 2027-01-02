/*
 * SPDX-FileCopyrightText: Copyright (c) 2027 Galih Tama <galpt@v.recipes>
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * A Vulkan layer that watches the video memory of a program on NVIDIA graphics
 * cards, and keeps what the program uses in it. It does nothing unless the
 * program itself lets the driver move its memory, and the driver has flow.
 */

#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include "flow_vram.h"

#define EXPORT		__attribute__((visibility("default")))

#define NVIDIA_VENDOR_ID	0x10de
/* The driver renews its list every 500 ms. Looking later than that avoids old news. */
#define STEPS_PER_UPDATE	24
#define STEP_INTERVAL_MS	25
#define DEFAULT_PRIORITY	0.5f	/* what Vulkan assumes if none is given */

/* What the chain below this layer offers to an instance */
struct instance {
	struct instance *next;
	void *key;
	VkInstance handle;
	VkDebugUtilsMessengerEXT messenger;
	PFN_vkGetInstanceProcAddr get_proc_addr;
	PFN_vkDestroyInstance destroy_instance;
	PFN_vkGetPhysicalDeviceProperties2 get_properties2;
	PFN_vkGetPhysicalDeviceFeatures2 get_features2;
	PFN_vkEnumerateDeviceExtensionProperties enumerate_extensions;
	PFN_vkGetPhysicalDeviceMemoryProperties get_memory_properties;
	PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger;
};

/* The same for a device, and its memory if the layer takes care of it */
struct device {
	struct device *next;
	void *key;
	VkDevice handle;
	PFN_vkGetDeviceProcAddr get_proc_addr;
	PFN_vkDestroyDevice destroy_device;
	PFN_vkAllocateMemory allocate_memory;
	PFN_vkFreeMemory free_memory;
	PFN_vkSetDeviceMemoryPriorityEXT set_priority;
	PFN_vkQueuePresentKHR queue_present;
	PFN_vkCreateImage create_image;
	PFN_vkDestroyImage destroy_image;
	PFN_vkBindImageMemory bind_image;
	PFN_vkBindImageMemory2 bind_image2;

	bool active;
	VkPhysicalDeviceMemoryProperties memory_properties;
	int list_fd;

	pthread_t thread;
	pthread_cond_t wake;
	bool stop;
	atomic_ulong presented;

	pthread_mutex_t lock;			/* for everything below */
	struct flow_vram *vram;
	struct written_image *written_images;
};

/* An image that the GPU writes to, and that has no memory yet */
struct written_image {
	struct written_image *next;
	VkImage handle;
};

static pthread_mutex_t registry_lock = PTHREAD_MUTEX_INITIALIZER;
static struct instance *instances;
static struct device *devices;

/* The address that the driver reports while it allocates memory in this thread */
static _Thread_local struct {
	bool expected;
	bool found;
	uint64_t address;
	uint64_t size;
} reported;

/*
 * Helpers
 */

static uint64_t now_ms(void)
{
	struct timespec now;

	clock_gettime(CLOCK_MONOTONIC, &now);

	return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
}

/* All handles of an instance or a device start with the same pointer. */
static void *key_of(const void *handle)
{
	return *(void *const *)handle;
}

static struct instance *find_instance(const void *handle)
{
	struct instance *instance;

	pthread_mutex_lock(&registry_lock);
	for (instance = instances; instance && instance->key != key_of(handle);)
		instance = instance->next;
	pthread_mutex_unlock(&registry_lock);

	return instance;
}

static struct device *find_device(const void *handle)
{
	struct device *device;

	pthread_mutex_lock(&registry_lock);
	for (device = devices; device && device->key != key_of(handle);)
		device = device->next;
	pthread_mutex_unlock(&registry_lock);

	return device;
}

static const void *find_in_chain(const void *chain, VkStructureType type)
{
	const VkBaseInStructure *entry = chain;

	while (entry && entry->sType != type)
		entry = entry->pNext;

	return entry;
}

static bool has_name(const char *const *names, uint32_t count, const char *name)
{
	for (uint32_t i = 0; i < count; i++) {
		if (!strcmp(names[i], name))
			return true;
	}

	return false;
}

/* A copy of the names with one more at the end. Free it, but not the names. */
static const char **add_name(const char *const *names, uint32_t count, const char *name)
{
	const char **copy = malloc((count + 1) * sizeof(*copy));

	if (!copy)
		return NULL;
	if (count)
		memcpy(copy, names, count * sizeof(*copy));
	copy[count] = name;

	return copy;
}

/*
 * The list that the driver keeps
 */

/* Returns -1 if the driver of this graphics card has no such list. */
static int open_list(const VkPhysicalDevicePCIBusInfoPropertiesEXT *bus)
{
	char path[96];

	snprintf(path, sizeof(path), "/proc/driver/nvidia/gpus/%04x:%02x:%02x.%x/flow_memory",
		 bus->pciDomain, bus->pciBus, bus->pciDevice, bus->pciFunction);

	return open(path, O_RDONLY | O_CLOEXEC);
}

/* The whole text, or NULL. Free it. */
static char *read_list(int fd)
{
	size_t room = 65536, length = 0;
	char *text = malloc(room);

	while (text) {
		const ssize_t got = pread(fd, text + length, room - length - 1, (off_t)length);

		if (got < 0 && errno == EINTR)
			continue;
		if (got < 0) {
			free(text);
			return NULL;
		}
		if (got == 0) {
			text[length] = '\0';
			return text;
		}

		length += (size_t)got;
		if (room - length < 4096) {
			char *larger = realloc(text, room * 2);

			if (!larger) {
				free(text);
				return NULL;
			}
			text = larger;
			room *= 2;
		}
	}

	return NULL;
}

static bool parse_line(const char *line, struct flow_listed *listed)
{
	unsigned long long address, size, age, used_bytes;
	char place[8], age_text[24];

	if (sscanf(line, "%llx %llu %7s %23s %llu", &address, &size, place, age_text,
		   &used_bytes) != 5)
		return false;

	listed->address = address;
	listed->size = size;
	listed->is_video = !strcmp(place, "video");
	listed->has_age = sscanf(age_text, "%llu", &age) == 1;
	listed->age_ms = listed->has_age ? age : 0;
	listed->used_bytes = used_bytes;

	return true;
}

static void update(struct device *device)
{
	struct flow_listed *listed;
	unsigned long long free_bytes;
	size_t lines = 0, count = 0;
	char *text = read_list(device->list_fd);

	if (!text)
		return;

	for (const char *c = text; *c; c++)
		lines += *c == '\n';

	listed = malloc((lines + 1) * sizeof(*listed));
	if (listed && sscanf(text, "free %llu", &free_bytes) == 1) {
		for (const char *line = strchr(text, '\n'); line && line[1]; line = strchr(line + 1, '\n'))
			count += parse_line(line + 1, &listed[count]);

		pthread_mutex_lock(&device->lock);
		flow_vram_update(device->vram, listed, count, free_bytes, now_ms());
		pthread_mutex_unlock(&device->lock);
	}

	free(listed);
	free(text);
}

static void *watch(void *argument)
{
	struct device *device = argument;
	unsigned long seen = 0;
	unsigned int step = 0;
	struct timespec next;

	clock_gettime(CLOCK_MONOTONIC, &next);

	pthread_mutex_lock(&device->lock);
	while (!device->stop) {
		unsigned long presented;

		next.tv_nsec += STEP_INTERVAL_MS * 1000000l;
		next.tv_sec += next.tv_nsec / 1000000000;
		next.tv_nsec %= 1000000000;
		while (!device->stop &&
		       pthread_cond_timedwait(&device->wake, &device->lock, &next) != ETIMEDOUT)
			;
		if (device->stop)
			break;

		flow_vram_step(device->vram, now_ms());
		if (++step % STEPS_PER_UPDATE)
			continue;

		/* Without new pictures, it is no sign of anything that memory is unused. */
		presented = atomic_load(&device->presented);
		if (presented == seen)
			continue;
		seen = presented;

		pthread_mutex_unlock(&device->lock);
		update(device);
		pthread_mutex_lock(&device->lock);
	}
	pthread_mutex_unlock(&device->lock);

	return NULL;
}

static void set_priority(void *context, uint64_t memory, float priority)
{
	struct device *device = context;

	device->set_priority(device->handle, (VkDeviceMemory)memory, priority);
}

static bool start_watching(struct device *device)
{
	pthread_condattr_t attributes;
	bool started;

	device->vram = flow_vram_create(set_priority, device, now_ms());
	if (!device->vram)
		return false;

	pthread_condattr_init(&attributes);
	pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);
	pthread_cond_init(&device->wake, &attributes);
	pthread_condattr_destroy(&attributes);

	started = pthread_create(&device->thread, NULL, watch, device) == 0;
	if (!started) {
		pthread_cond_destroy(&device->wake);
		flow_vram_destroy(device->vram);
		device->vram = NULL;
	}

	return started;
}

static void stop_watching(struct device *device)
{
	pthread_mutex_lock(&device->lock);
	device->stop = true;
	pthread_cond_signal(&device->wake);
	pthread_mutex_unlock(&device->lock);

	pthread_join(device->thread, NULL);
	pthread_cond_destroy(&device->wake);

	if (getenv("FLOW_VRAM_STATS")) {
		const struct flow_vram_stats *stats = flow_vram_get_stats(device->vram);

		fprintf(stderr, "flow-vram: %lu moved in, %lu moved out, %lu refused, %lu without idle memory\n",
			stats->moved_in, stats->moved_out, stats->refused, stats->nothing_idle);
	}

	while (device->written_images) {
		struct written_image *next = device->written_images->next;

		free(device->written_images);
		device->written_images = next;
	}
	flow_vram_destroy(device->vram);
	close(device->list_fd);
}

/*
 * Instances
 */

static VKAPI_ATTR VkBool32 VKAPI_CALL on_address(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
						 VkDebugUtilsMessageTypeFlagsEXT types,
						 const VkDebugUtilsMessengerCallbackDataEXT *data,
						 void *user)
{
	const VkDeviceAddressBindingCallbackDataEXT *binding =
		find_in_chain(data->pNext, VK_STRUCTURE_TYPE_DEVICE_ADDRESS_BINDING_CALLBACK_DATA_EXT);

	(void)severity;
	(void)types;
	(void)user;

	if (binding && reported.expected && !reported.found &&
	    binding->bindingType == VK_DEVICE_ADDRESS_BINDING_TYPE_BIND_EXT) {
		reported.found = true;
		reported.address = binding->baseAddress;
		reported.size = binding->size;
	}

	return VK_FALSE;
}

static void create_messenger(struct instance *instance)
{
	const VkDebugUtilsMessengerCreateInfoEXT info = {
		.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
		.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT |
				   VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT |
				   VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
				   VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
		.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_DEVICE_ADDRESS_BINDING_BIT_EXT,
		.pfnUserCallback = on_address,
	};
	PFN_vkCreateDebugUtilsMessengerEXT create = (PFN_vkCreateDebugUtilsMessengerEXT)
		instance->get_proc_addr(instance->handle, "vkCreateDebugUtilsMessengerEXT");

	instance->destroy_messenger = (PFN_vkDestroyDebugUtilsMessengerEXT)
		instance->get_proc_addr(instance->handle, "vkDestroyDebugUtilsMessengerEXT");

	if (!create || !instance->destroy_messenger ||
	    create(instance->handle, &info, NULL, &instance->messenger) != VK_SUCCESS)
		instance->messenger = VK_NULL_HANDLE;
}

static VkLayerInstanceCreateInfo *instance_link(const VkInstanceCreateInfo *info)
{
	const VkLayerInstanceCreateInfo *link = info->pNext;

	while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO &&
			 link->function == VK_LAYER_LINK_INFO))
		link = link->pNext;

	return (VkLayerInstanceCreateInfo *)link;
}

static VKAPI_ATTR VkResult VKAPI_CALL flow_CreateInstance(const VkInstanceCreateInfo *info,
							  const VkAllocationCallbacks *allocator,
							  VkInstance *handle)
{
	VkLayerInstanceCreateInfo *link = instance_link(info);
	VkInstanceCreateInfo changed = *info;
	VkLayerInstanceLink *below;
	struct instance *instance;
	const char **names = NULL;
	PFN_vkGetInstanceProcAddr get_proc_addr;
	PFN_vkCreateInstance create;
	VkResult result;

	if (!link)
		return VK_ERROR_INITIALIZATION_FAILED;

	get_proc_addr = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
	below = link->u.pLayerInfo->pNext;
	create = (PFN_vkCreateInstance)get_proc_addr(NULL, "vkCreateInstance");
	if (!create)
		return VK_ERROR_INITIALIZATION_FAILED;

	instance = calloc(1, sizeof(*instance));
	if (!instance)
		return VK_ERROR_OUT_OF_HOST_MEMORY;

	if (!has_name(info->ppEnabledExtensionNames, info->enabledExtensionCount,
		      VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
		names = add_name(info->ppEnabledExtensionNames, info->enabledExtensionCount,
				 VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
	if (names) {
		changed.ppEnabledExtensionNames = names;
		changed.enabledExtensionCount++;
	}

	link->u.pLayerInfo = below;
	result = create(&changed, allocator, handle);
	if (result != VK_SUCCESS && names) {
		/* The program has to start without the layer's wish, too. */
		link->u.pLayerInfo = below;
		result = create(info, allocator, handle);
	}
	free(names);
	if (result != VK_SUCCESS) {
		free(instance);
		return result;
	}

	instance->handle = *handle;
	instance->key = key_of(*handle);
	instance->get_proc_addr = get_proc_addr;
#define LOAD(field, name) instance->field = (PFN_##name)get_proc_addr(*handle, #name)
	LOAD(destroy_instance, vkDestroyInstance);
	LOAD(get_properties2, vkGetPhysicalDeviceProperties2);
	LOAD(get_features2, vkGetPhysicalDeviceFeatures2);
	LOAD(enumerate_extensions, vkEnumerateDeviceExtensionProperties);
	LOAD(get_memory_properties, vkGetPhysicalDeviceMemoryProperties);
#undef LOAD
	create_messenger(instance);

	pthread_mutex_lock(&registry_lock);
	instance->next = instances;
	instances = instance;
	pthread_mutex_unlock(&registry_lock);

	return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL flow_DestroyInstance(VkInstance handle,
						       const VkAllocationCallbacks *allocator)
{
	struct instance *instance;
	struct instance **link;

	if (!handle)
		return;

	instance = find_instance(handle);
	pthread_mutex_lock(&registry_lock);
	for (link = &instances; *link != instance;)
		link = &(*link)->next;
	*link = instance->next;
	pthread_mutex_unlock(&registry_lock);

	if (instance->messenger)
		instance->destroy_messenger(handle, instance->messenger, NULL);
	instance->destroy_instance(handle, allocator);
	free(instance);
}

/*
 * Devices
 */

static bool offers_extension(const struct instance *instance, VkPhysicalDevice physical,
			     const char *name)
{
	VkExtensionProperties *extensions;
	uint32_t count = 0;
	bool found = false;

	if (instance->enumerate_extensions(physical, NULL, &count, NULL) != VK_SUCCESS || !count)
		return false;
	extensions = malloc(count * sizeof(*extensions));
	if (!extensions)
		return false;

	if (instance->enumerate_extensions(physical, NULL, &count, extensions) >= VK_SUCCESS) {
		for (uint32_t i = 0; i < count && !found; i++)
			found = !strcmp(extensions[i].extensionName, name);
	}
	free(extensions);

	return found;
}

/* Does the program let the driver move its memory? */
static bool wants_pageable(const VkDeviceCreateInfo *info)
{
	const VkPhysicalDevicePageableDeviceLocalMemoryFeaturesEXT *features = find_in_chain(
		info->pNext,
		VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PAGEABLE_DEVICE_LOCAL_MEMORY_FEATURES_EXT);

	return features && features->pageableDeviceLocalMemory &&
	       has_name(info->ppEnabledExtensionNames, info->enabledExtensionCount,
			VK_EXT_PAGEABLE_DEVICE_LOCAL_MEMORY_EXTENSION_NAME);
}

/* The open list of the driver if the layer can work with this device, or -1 */
static int open_list_of(const struct instance *instance, VkPhysicalDevice physical,
			const VkDeviceCreateInfo *info)
{
	VkPhysicalDevicePCIBusInfoPropertiesEXT bus = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT,
	};
	VkPhysicalDeviceProperties2 properties = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
		.pNext = &bus,
	};
	VkPhysicalDeviceAddressBindingReportFeaturesEXT report = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ADDRESS_BINDING_REPORT_FEATURES_EXT,
	};
	VkPhysicalDeviceFeatures2 features = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
		.pNext = &report,
	};

	if (!instance->messenger || !instance->get_properties2 || !instance->get_features2 ||
	    !wants_pageable(info) ||
	    !offers_extension(instance, physical, VK_EXT_PCI_BUS_INFO_EXTENSION_NAME) ||
	    !offers_extension(instance, physical, VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME))
		return -1;

	instance->get_properties2(physical, &properties);
	if (properties.properties.vendorID != NVIDIA_VENDOR_ID)
		return -1;

	instance->get_features2(physical, &features);
	if (!report.reportAddressBinding)
		return -1;

	return open_list(&bus);
}

static VkLayerDeviceCreateInfo *device_link(const VkDeviceCreateInfo *info)
{
	const VkLayerDeviceCreateInfo *link = info->pNext;

	while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO &&
			 link->function == VK_LAYER_LINK_INFO))
		link = link->pNext;

	return (VkLayerDeviceCreateInfo *)link;
}

/*
 * Asks for reports of addresses in addition to what the program wants. Returns
 * false if the program has its own opinion on that, or memory ran out.
 */
static bool add_reports(VkDeviceCreateInfo *info,
			VkPhysicalDeviceAddressBindingReportFeaturesEXT *report,
			const char ***names)
{
	const VkPhysicalDeviceAddressBindingReportFeaturesEXT *own =
		find_in_chain(info->pNext, report->sType);

	*names = NULL;
	if (own)
		return own->reportAddressBinding;

	if (!has_name(info->ppEnabledExtensionNames, info->enabledExtensionCount,
		      VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME)) {
		*names = add_name(info->ppEnabledExtensionNames, info->enabledExtensionCount,
				  VK_EXT_DEVICE_ADDRESS_BINDING_REPORT_EXTENSION_NAME);
		if (!*names)
			return false;
		info->ppEnabledExtensionNames = *names;
		info->enabledExtensionCount++;
	}

	report->pNext = (void *)info->pNext;
	info->pNext = report;

	return true;
}

static VKAPI_ATTR VkResult VKAPI_CALL flow_CreateDevice(VkPhysicalDevice physical,
							const VkDeviceCreateInfo *info,
							const VkAllocationCallbacks *allocator,
							VkDevice *handle)
{
	VkPhysicalDeviceAddressBindingReportFeaturesEXT report = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ADDRESS_BINDING_REPORT_FEATURES_EXT,
		.reportAddressBinding = VK_TRUE,
	};
	struct instance *instance = find_instance(physical);
	VkLayerDeviceCreateInfo *link = device_link(info);
	VkDeviceCreateInfo changed = *info;
	VkLayerDeviceLink *below;
	PFN_vkGetInstanceProcAddr get_instance_proc_addr;
	PFN_vkGetDeviceProcAddr get_proc_addr;
	PFN_vkCreateDevice create;
	struct device *device;
	const char **names = NULL;
	VkResult result;

	if (!link || !instance)
		return VK_ERROR_INITIALIZATION_FAILED;

	get_instance_proc_addr = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
	get_proc_addr = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
	below = link->u.pLayerInfo->pNext;
	create = (PFN_vkCreateDevice)get_instance_proc_addr(instance->handle, "vkCreateDevice");
	if (!create)
		return VK_ERROR_INITIALIZATION_FAILED;

	device = calloc(1, sizeof(*device));
	if (!device)
		return VK_ERROR_OUT_OF_HOST_MEMORY;

	device->list_fd = open_list_of(instance, physical, info);
	device->active = device->list_fd >= 0 && add_reports(&changed, &report, &names);

	link->u.pLayerInfo = below;
	result = create(physical, &changed, allocator, handle);
	if (result != VK_SUCCESS && device->active) {
		device->active = false;
		link->u.pLayerInfo = below;
		result = create(physical, info, allocator, handle);
	}
	free(names);
	if (result != VK_SUCCESS) {
		if (device->list_fd >= 0)
			close(device->list_fd);
		free(device);
		return result;
	}

	device->handle = *handle;
	device->key = key_of(*handle);
	device->get_proc_addr = get_proc_addr;
#define LOAD(field, name) device->field = (PFN_##name)get_proc_addr(*handle, #name)
	LOAD(destroy_device, vkDestroyDevice);
	LOAD(allocate_memory, vkAllocateMemory);
	LOAD(free_memory, vkFreeMemory);
	LOAD(set_priority, vkSetDeviceMemoryPriorityEXT);
	LOAD(queue_present, vkQueuePresentKHR);
	LOAD(create_image, vkCreateImage);
	LOAD(destroy_image, vkDestroyImage);
	LOAD(bind_image, vkBindImageMemory);
	LOAD(bind_image2, vkBindImageMemory2);
	if (!device->bind_image2)
		device->bind_image2 = (PFN_vkBindImageMemory2)
			get_proc_addr(*handle, "vkBindImageMemory2KHR");
#undef LOAD
	pthread_mutex_init(&device->lock, NULL);
	instance->get_memory_properties(physical, &device->memory_properties);

	device->active = device->active && device->set_priority && start_watching(device);
	if (!device->active && device->list_fd >= 0)
		close(device->list_fd);

	pthread_mutex_lock(&registry_lock);
	device->next = devices;
	devices = device;
	pthread_mutex_unlock(&registry_lock);

	return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL flow_DestroyDevice(VkDevice handle,
						     const VkAllocationCallbacks *allocator)
{
	struct device *device;
	struct device **link;

	if (!handle)
		return;

	device = find_device(handle);
	pthread_mutex_lock(&registry_lock);
	for (link = &devices; *link != device;)
		link = &(*link)->next;
	*link = device->next;
	pthread_mutex_unlock(&registry_lock);

	if (device->active)
		stop_watching(device);
	device->destroy_device(handle, allocator);
	pthread_mutex_destroy(&device->lock);
	free(device);
}

/*
 * Memory
 */

/*
 * Memory that the CPU can write to stays where the driver put it, and so does what
 * other programs can use too, as the list only tells about this one.
 */
static bool is_movable(const struct device *device, const VkMemoryAllocateInfo *info)
{
	const VkMemoryPropertyFlags flags =
		device->memory_properties.memoryTypes[info->memoryTypeIndex].propertyFlags;
	const VkExportMemoryAllocateInfo *exported =
		find_in_chain(info->pNext, VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO);

	return (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
	       !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
	       !(exported && exported->handleTypes) &&
	       !find_in_chain(info->pNext, VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR);
}

static VKAPI_ATTR VkResult VKAPI_CALL flow_AllocateMemory(VkDevice handle,
							  const VkMemoryAllocateInfo *info,
							  const VkAllocationCallbacks *allocator,
							  VkDeviceMemory *memory)
{
	struct device *device = find_device(handle);
	const VkMemoryPriorityAllocateInfoEXT *priority;
	VkResult result;

	if (!device->active || !is_movable(device, info))
		return device->allocate_memory(handle, info, allocator, memory);

	reported.expected = true;
	reported.found = false;
	result = device->allocate_memory(handle, info, allocator, memory);
	reported.expected = false;
	if (result != VK_SUCCESS || !reported.found)
		return result;

	priority = find_in_chain(info->pNext, VK_STRUCTURE_TYPE_MEMORY_PRIORITY_ALLOCATE_INFO_EXT);
	pthread_mutex_lock(&device->lock);
	flow_vram_add(device->vram, (uint64_t)*memory, reported.address, reported.size,
		      priority ? priority->priority : DEFAULT_PRIORITY);
	pthread_mutex_unlock(&device->lock);

	return result;
}

static VKAPI_ATTR void VKAPI_CALL flow_FreeMemory(VkDevice handle, VkDeviceMemory memory,
						  const VkAllocationCallbacks *allocator)
{
	struct device *device = find_device(handle);

	if (device->active && memory) {
		pthread_mutex_lock(&device->lock);
		flow_vram_remove(device->vram, (uint64_t)memory);
		pthread_mutex_unlock(&device->lock);
	}

	device->free_memory(handle, memory, allocator);
}

static VKAPI_ATTR void VKAPI_CALL flow_SetDeviceMemoryPriorityEXT(VkDevice handle,
								  VkDeviceMemory memory,
								  float priority)
{
	struct device *device = find_device(handle);

	if (!device->active) {
		device->set_priority(handle, memory, priority);
		return;
	}

	pthread_mutex_lock(&device->lock);
	flow_vram_set_app_priority(device->vram, (uint64_t)memory, priority);
	device->set_priority(handle, memory, priority);
	pthread_mutex_unlock(&device->lock);
}

/*
 * Images
 */

static VKAPI_ATTR VkResult VKAPI_CALL flow_CreateImage(VkDevice handle,
						       const VkImageCreateInfo *info,
						       const VkAllocationCallbacks *allocator,
						       VkImage *image)
{
	struct device *device = find_device(handle);
	const VkResult result = device->create_image(handle, info, allocator, image);
	struct written_image *written;

	if (result != VK_SUCCESS || !device->active ||
	    !(info->usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
			     VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
			     VK_IMAGE_USAGE_STORAGE_BIT)))
		return result;

	written = malloc(sizeof(*written));
	if (written) {
		written->handle = *image;
		pthread_mutex_lock(&device->lock);
		written->next = device->written_images;
		device->written_images = written;
		pthread_mutex_unlock(&device->lock);
	}

	return result;
}

/* Returns whether the image was known. The lock must be held. */
static bool forget_written_image(struct device *device, VkImage image)
{
	struct written_image **link = &device->written_images;
	struct written_image *written;

	while (*link && (*link)->handle != image)
		link = &(*link)->next;
	written = *link;
	if (!written)
		return false;

	*link = written->next;
	free(written);

	return true;
}

static void note_bound_image(struct device *device, VkImage image, VkDeviceMemory memory)
{
	if (!device->active || !memory)
		return;

	pthread_mutex_lock(&device->lock);
	if (forget_written_image(device, image))
		flow_vram_set_written(device->vram, (uint64_t)memory);
	pthread_mutex_unlock(&device->lock);
}

static VKAPI_ATTR void VKAPI_CALL flow_DestroyImage(VkDevice handle, VkImage image,
						    const VkAllocationCallbacks *allocator)
{
	struct device *device = find_device(handle);

	if (device->active && image) {
		pthread_mutex_lock(&device->lock);
		forget_written_image(device, image);
		pthread_mutex_unlock(&device->lock);
	}

	device->destroy_image(handle, image, allocator);
}

static VKAPI_ATTR VkResult VKAPI_CALL flow_BindImageMemory(VkDevice handle, VkImage image,
							   VkDeviceMemory memory,
							   VkDeviceSize offset)
{
	struct device *device = find_device(handle);
	const VkResult result = device->bind_image(handle, image, memory, offset);

	if (result == VK_SUCCESS)
		note_bound_image(device, image, memory);

	return result;
}

static VKAPI_ATTR VkResult VKAPI_CALL flow_BindImageMemory2(VkDevice handle, uint32_t count,
							    const VkBindImageMemoryInfo *infos)
{
	struct device *device = find_device(handle);
	const VkResult result = device->bind_image2(handle, count, infos);

	for (uint32_t i = 0; result == VK_SUCCESS && i < count; i++)
		note_bound_image(device, infos[i].image, infos[i].memory);

	return result;
}

static VKAPI_ATTR VkResult VKAPI_CALL flow_QueuePresentKHR(VkQueue queue,
							   const VkPresentInfoKHR *info)
{
	struct device *device = find_device(queue);

	atomic_fetch_add(&device->presented, 1);

	return device->queue_present(queue, info);
}

/*
 * The functions that the loader asks for
 */

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL flow_GetDeviceProcAddr(VkDevice handle,
								       const char *name);
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL flow_GetInstanceProcAddr(VkInstance handle,
									 const char *name);

struct function {
	const char *name;
	PFN_vkVoidFunction function;
};

#define FUNCTION(name) { "vk" #name, (PFN_vkVoidFunction)flow_##name }

static const struct function instance_functions[] = {
	FUNCTION(GetInstanceProcAddr),
	FUNCTION(CreateInstance),
	FUNCTION(DestroyInstance),
	FUNCTION(CreateDevice),
};

static const struct function device_functions[] = {
	FUNCTION(GetDeviceProcAddr),
	FUNCTION(DestroyDevice),
	FUNCTION(AllocateMemory),
	FUNCTION(FreeMemory),
	FUNCTION(SetDeviceMemoryPriorityEXT),
	FUNCTION(CreateImage),
	FUNCTION(DestroyImage),
	FUNCTION(BindImageMemory),
	FUNCTION(BindImageMemory2),
	{ "vkBindImageMemory2KHR", (PFN_vkVoidFunction)flow_BindImageMemory2 },
	FUNCTION(QueuePresentKHR),
};

static PFN_vkVoidFunction find_function(const struct function *functions, size_t count,
					const char *name)
{
	for (size_t i = 0; i < count; i++) {
		if (!strcmp(functions[i].name, name))
			return functions[i].function;
	}

	return NULL;
}

#define FIND_FUNCTION(functions, name) \
	find_function(functions, sizeof(functions) / sizeof((functions)[0]), name)

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL flow_GetDeviceProcAddr(VkDevice handle,
								       const char *name)
{
	const PFN_vkVoidFunction own = FIND_FUNCTION(device_functions, name);
	const PFN_vkVoidFunction next = find_device(handle)->get_proc_addr(handle, name);

	/* A function that the device does not have stays missing. */
	return own && next ? own : next;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL flow_GetInstanceProcAddr(VkInstance handle,
									 const char *name)
{
	PFN_vkVoidFunction own = FIND_FUNCTION(instance_functions, name);
	PFN_vkVoidFunction next;

	if (own)
		return own;
	if (!handle)
		return NULL;

	own = FIND_FUNCTION(device_functions, name);
	next = find_instance(handle)->get_proc_addr(handle, name);

	return own && next ? own : next;
}

EXPORT VKAPI_ATTR VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *interface)
{
	if (interface->loaderLayerInterfaceVersion < 2)
		return VK_ERROR_INITIALIZATION_FAILED;

	interface->loaderLayerInterfaceVersion = 2;
	interface->pfnGetInstanceProcAddr = flow_GetInstanceProcAddr;
	interface->pfnGetDeviceProcAddr = flow_GetDeviceProcAddr;
	interface->pfnGetPhysicalDeviceProcAddr = NULL;

	return VK_SUCCESS;
}
