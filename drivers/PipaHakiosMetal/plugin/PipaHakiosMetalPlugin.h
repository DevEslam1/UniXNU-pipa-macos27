// SPDX-License-Identifier: MIT OR BSD-2-Clause-Patent
// macOS 27.3 (MacOSX27.0.sdk) Objective-C++ Metal.framework Plugin targeting Qualcomm Adreno 650 (a6xx_gen3).
// Implements MetalPluginClassName = PipaMTLDevice (`initWithAcceleratorPort:`) and the minimum viable
// clear + textured quad + IOSurface present pipeline over `drivers/PipaHakiosMetal` (0x79/0x7a/0x7d/0x7e/0x7f).
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurface.h>
#import <IOKit/IOKitLib.h>

#include "../PipaHakiosMetal.h"
#include "../A650AirCompiler.h"
#include "../A650ShaderCache.h"
#include "../A650SubAlloc.h"
#include "../A650HazardTracker.h"

NS_ASSUME_NONNULL_BEGIN

@class PipaMTLDevice;
@class PipaMTLBuffer;
@class PipaMTLTexture;
@class PipaMTLSamplerState;
@class PipaMTLLibrary;
@class PipaMTLFunction;
@class PipaMTLRenderPipelineState;
@class PipaMTLComputePipelineState;
@class PipaMTLCommandQueue;
@class PipaMTLCommandBuffer;
@class PipaMTLRenderCommandEncoder;
@class PipaMTLBlitCommandEncoder;
@class PipaMTLComputeCommandEncoder;

// macOS 27.3 Metal.framework requires MetalPluginClassName to subclass IOGPUMetalDevice,
// while the returned device object itself MUST subclass _MTLDevice (never IOGPUMetalDevice),
// because IOGPUMetalDevice's own initializer opens an IOGPU user client and its uninitialized
// ivars abort inside +[IOGPUMetalDevice registerAcceleratorService:].
// (Matched against UniXNU NativeAdrenoMetalPlugin.mm & hakios ArcturusEngineCA.m.)
@interface _MTLDevice : NSObject
- (instancetype)init;
@end

@interface IOGPUMetalDevice : NSObject
- (nullable instancetype)initWithAcceleratorPort:(io_service_t)acceleratorPort;
@end

@interface PipaMTLDeviceLoader : IOGPUMetalDevice
- (nullable instancetype)initWithAcceleratorPort:(io_service_t)acceleratorPort;
@end

@interface PipaMTLDevice : _MTLDevice <MTLDevice>
@property (nonatomic, readonly) pipa_hm_device_t *hmDevice;
@property (nonatomic, readonly) a650_scache_t *shaderCache;
@property (nonatomic, readonly) a650_suballoc_t *subAlloc;
@property (nonatomic, readonly) a650_hazard_tracker_t *hazardTracker;
@property (nonatomic, readonly) NSObject *scacheLock;
@property (nonatomic, readonly) NSObject *subAllocLock;
@property (nonatomic, readonly) NSObject *hazardLock;
@property (nonatomic, readonly) BOOL xr10Enabled;

// Standard Metal.framework plugin entrypoint invoked by Metal when loading MetalPluginClassName:
- (nullable instancetype)initWithAcceleratorPort:(io_service_t)acceleratorPort;
// Convenience standalone opener for unit/bring-up harnesses:
- (nullable instancetype)initWithHakiosService;

// Core MTLDevice resource & pipeline creation:
- (nullable id<MTLCommandQueue>)newCommandQueue;
- (nullable id<MTLBuffer>)newBufferWithLength:(NSUInteger)length options:(MTLResourceOptions)options;
- (nullable id<MTLBuffer>)newBufferWithBytes:(const void *)pointer length:(NSUInteger)length options:(MTLResourceOptions)options;
- (nullable id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)descriptor;
- (nullable id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)descriptor
                                          iosurface:(IOSurfaceRef)iosurface
                                              plane:(NSUInteger)plane;
- (nullable id<MTLSamplerState>)newSamplerStateWithDescriptor:(MTLSamplerDescriptor *)descriptor;
- (nullable id<MTLLibrary>)newLibraryWithData:(dispatch_data_t)data error:(NSError * _Nullable * _Nullable)error;
- (nullable id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)descriptor
                                                                      error:(NSError * _Nullable * _Nullable)error;
- (nullable id<MTLComputePipelineState>)newComputePipelineStateWithFunction:(id<MTLFunction>)computeFunction
                                                                      error:(NSError * _Nullable * _Nullable)error;
- (void)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)descriptor
                           completionHandler:(MTLNewRenderPipelineStateCompletionHandler)completionHandler;
- (void)newComputePipelineStateWithFunction:(id<MTLFunction>)computeFunction
                          completionHandler:(MTLNewComputePipelineStateCompletionHandler)completionHandler;

// macOS 27.3 MTL4 protocol selectors (required by WindowServer on MacOSX27.0.sdk):
- (nullable id)newMTL4CommandQueue;
- (nullable id)newMTL4ArchiveWithURL:(NSURL *)url error:(NSError * _Nullable * _Nullable)error;
- (nullable id)newTensorWithDescriptor:(id)descriptor error:(NSError * _Nullable * _Nullable)error;
- (nullable id)newTextureViewPoolWithDescriptor:(id)descriptor error:(NSError * _Nullable * _Nullable)error;
- (BOOL)supportsExtendedXR10Formats;
// Async IB ring slot acquisition (8 reusable userptr IB BOs; waits only on slot wraparound):
- (BOOL)submitAsyncPM4:(pipa_hm_cmdbuf_t *)cb fenceOut:(uint32_t *)fenceOut;
- (BOOL)submitAsyncPM4:(pipa_hm_cmdbuf_t *)cb immediate:(BOOL)immediate fenceOut:(uint32_t *)fenceOut;
- (uint32_t)flushPendingBatch;
- (dispatch_queue_t)completionQueue;

@end

@interface PipaMTLBuffer : NSObject <MTLBuffer>
@property (nonatomic, readonly) pipa_hm_bo_t bo;
@property (nonatomic, readonly) NSUInteger length;
@property (nonatomic, readonly) uint64_t gpuAddress;
- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device length:(NSUInteger)length bytes:(nullable const void *)bytes;
- (void *)contents;
@end

@interface PipaMTLTexture : NSObject <MTLTexture>
@property (nonatomic, readonly) pipa_hm_bo_t bo;
@property (nonatomic, readonly) pipa_hm_bo_t descBo;
@property (nonatomic, readonly) uint64_t descGpuAddress;
@property (nonatomic, readonly) a650_tex_desc_t texDesc;
@property (nonatomic, readonly) NSUInteger width;
@property (nonatomic, readonly) NSUInteger height;
@property (nonatomic, readonly) MTLPixelFormat pixelFormat;
@property (nonatomic, readonly, nullable) IOSurfaceRef iosurface;
- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device descriptor:(MTLTextureDescriptor *)desc;
- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device
                             descriptor:(MTLTextureDescriptor *)desc
                              iosurface:(IOSurfaceRef)surface
                                  plane:(NSUInteger)plane;
- (void)replaceRegion:(MTLRegion)region
          mipmapLevel:(NSUInteger)level
            withBytes:(const void *)pixelBytes
          bytesPerRow:(NSUInteger)bytesPerRow;
@end

@interface PipaMTLSamplerState : NSObject <MTLSamplerState>
@property (nonatomic, readonly) a650_samp_desc_t sampDesc;
@property (nonatomic, readonly) pipa_hm_bo_t bo;
@property (nonatomic, readonly) uint64_t gpuAddress;
- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device descriptor:(MTLSamplerDescriptor *)desc;
@end

@interface PipaMTLFunction : NSObject <MTLFunction>
@property (nonatomic, readonly) NSData *metallibData;
@property (nonatomic, readonly) a650_metallib_info_t info;
@property (nonatomic, readonly) NSString *name;
@property (nonatomic, readonly) MTLFunctionType functionType;
- (instancetype)initWithDevice:(PipaMTLDevice *)device data:(NSData *)data info:(a650_metallib_info_t)info;
@end

@interface PipaMTLLibrary : NSObject <MTLLibrary>
- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device data:(NSData *)data error:(NSError * _Nullable * _Nullable)error;
- (nullable id<MTLFunction>)newFunctionWithName:(NSString *)functionName;
@end

@interface PipaMTLRenderPipelineState : NSObject <MTLRenderPipelineState>
@property (nonatomic, readonly) pipa_hm_bo_t vsBo;
@property (nonatomic, readonly) uint32_t vsInstrlen;
@property (nonatomic, readonly) pipa_hm_bo_t fsBo;
@property (nonatomic, readonly) uint32_t fsInstrlen;
@property (nonatomic, readonly) BOOL blendEnabled;
- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device
                             descriptor:(MTLRenderPipelineDescriptor *)desc
                                  error:(NSError * _Nullable * _Nullable)error;
@end

@interface PipaMTLComputePipelineState : NSObject <MTLComputePipelineState>
@property (nonatomic, readonly) pipa_hm_bo_t csBo;
@property (nonatomic, readonly) uint32_t csInstrlen;
@property (nonatomic, readonly) uint32_t csConstlen;
@property (nonatomic, readonly) uint32_t csFullRegs;
@property (nonatomic, readonly) uint32_t csHalfRegs;
- (nullable instancetype)initWithDevice:(PipaMTLDevice *)device
                               function:(PipaMTLFunction *)fn
                                  error:(NSError * _Nullable * _Nullable)error;
@end

@interface PipaMTLCommandQueue : NSObject <MTLCommandQueue>
- (instancetype)initWithDevice:(PipaMTLDevice *)device;
- (nullable id<MTLCommandBuffer>)commandBuffer;
@end

@interface PipaMTLCommandBuffer : NSObject <MTLCommandBuffer>
@property (nonatomic, readonly) PipaMTLDevice *pipaDevice;
@property (nonatomic, readonly) pipa_hm_cmdbuf_t *hmCmdBuf;
- (instancetype)initWithQueue:(PipaMTLCommandQueue *)queue device:(PipaMTLDevice *)device;
- (nullable id<MTLRenderCommandEncoder>)renderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)descriptor;
- (nullable id<MTLBlitCommandEncoder>)blitCommandEncoder;
- (nullable id<MTLComputeCommandEncoder>)computeCommandEncoder;
- (void)presentIOSurfaceTexture:(PipaMTLTexture *)texture;
- (void)addCompletedHandler:(MTLCommandBufferHandler)block;
- (void)commit;
- (void)waitUntilCompleted;
@end

@interface PipaMTLRenderCommandEncoder : NSObject <MTLRenderCommandEncoder>
- (nullable instancetype)initWithCommandBuffer:(PipaMTLCommandBuffer *)cmdBuf
                                    descriptor:(MTLRenderPassDescriptor *)desc;
- (void)setViewport:(MTLViewport)viewport;
- (void)setScissorRect:(MTLScissorRect)rect;
- (void)setRenderPipelineState:(id<MTLRenderPipelineState>)pipelineState;
- (void)setVertexBuffer:(nullable id<MTLBuffer>)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index;
- (void)setFragmentBuffer:(nullable id<MTLBuffer>)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index;
- (void)setFragmentTexture:(nullable id<MTLTexture>)texture atIndex:(NSUInteger)index;
- (void)setFragmentSamplerState:(nullable id<MTLSamplerState>)sampler atIndex:(NSUInteger)index;
- (void)drawPrimitives:(MTLPrimitiveType)primitiveType vertexStart:(NSUInteger)vertexStart vertexCount:(NSUInteger)vertexCount;
- (void)drawIndexedPrimitives:(MTLPrimitiveType)primitiveType
                   indexCount:(NSUInteger)indexCount
                    indexType:(MTLIndexType)indexType
                  indexBuffer:(id<MTLBuffer>)indexBuffer
            indexBufferOffset:(NSUInteger)indexBufferOffset;
- (void)endEncoding;
@end

@interface PipaMTLBlitCommandEncoder : NSObject <MTLBlitCommandEncoder>
- (instancetype)initWithCommandBuffer:(PipaMTLCommandBuffer *)cmdBuf;
- (void)copyFromBuffer:(id<MTLBuffer>)sourceBuffer sourceOffset:(NSUInteger)sourceOffset
              toBuffer:(id<MTLBuffer>)destinationBuffer destinationOffset:(NSUInteger)destinationOffset
                  size:(NSUInteger)size;
- (void)endEncoding;
@end

@interface PipaMTLComputeCommandEncoder : NSObject <MTLComputeCommandEncoder>
- (instancetype)initWithCommandBuffer:(PipaMTLCommandBuffer *)cmdBuf;
- (void)setComputePipelineState:(id<MTLComputePipelineState>)state;
- (void)dispatchThreadgroups:(MTLSize)threadgroupsPerGrid threadsPerThreadgroup:(MTLSize)threadsPerThreadgroup;
- (void)endEncoding;
@end


@interface PipaMTLEvent : NSObject <MTLEvent>
- (instancetype)initWithDevice:(PipaMTLDevice *)device;
@end

@interface PipaMTLSharedEvent : PipaMTLEvent <MTLSharedEvent>
@property (atomic, readwrite) uint64_t signaledValue;
- (instancetype)initWithDevice:(PipaMTLDevice *)device;
- (void)notifyListener:(MTLSharedEventListener *)listener
               atValue:(uint64_t)value
                 block:(MTLSharedEventNotificationBlock)block;
- (BOOL)waitUntilSignaledValue:(uint64_t)value timeoutMS:(uint64_t)milliseconds;
- (nullable MTLSharedEventHandle *)newSharedEventHandle;
@end

@interface PipaMTLFence : NSObject <MTLFence>
- (instancetype)initWithDevice:(PipaMTLDevice *)device;
@end

@interface PipaMTLHeap : NSObject <MTLHeap>
- (instancetype)initWithDevice:(PipaMTLDevice *)device descriptor:(MTLHeapDescriptor *)desc;
@end

@interface PipaMTLBinaryArchive : NSObject <MTLBinaryArchive>
- (instancetype)initWithDevice:(PipaMTLDevice *)device descriptor:(MTLBinaryArchiveDescriptor *)desc;
@end

@interface PipaMTLResidencySet : NSObject
- (instancetype)initWithDevice:(PipaMTLDevice *)device descriptor:(nullable id)desc;
- (void)addAllocation:(id)allocation;
- (void)addAllocations:(const id _Nonnull * _Nonnull)allocations count:(NSUInteger)count;
- (void)removeAllocation:(id)allocation;
- (void)removeAllAllocations;
- (void)commit;
- (void)requestResidency;
- (void)endResidency;
@property (nonatomic, readonly) NSUInteger allocationCount;
@property (nonatomic, readonly) uint64_t allocatedSize;
@property (nonatomic, readonly) NSArray *allAllocations;
@end

@interface PipaMTLArgumentEncoder : NSObject <MTLArgumentEncoder>
- (instancetype)initWithDevice:(PipaMTLDevice *)device arguments:(nullable NSArray *)arguments;
@end

@interface PipaMTLParallelRenderCommandEncoder : NSObject <MTLParallelRenderCommandEncoder>
- (instancetype)initWithCommandBuffer:(PipaMTLCommandBuffer *)cmdBuf
                           descriptor:(MTLRenderPassDescriptor *)desc;
@end

NS_ASSUME_NONNULL_END
