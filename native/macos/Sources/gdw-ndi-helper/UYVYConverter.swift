import CoreVideo
import Foundation
import Metal

private struct UYVYShaderParams {
    var width: UInt32
    var height: UInt32
    var pairsPerRow: UInt32
    var kr: Float
    var kg: Float
    var kb: Float
}

/// Convierte fotogramas BGRA de ScreenCaptureKit a UYVY 4:2:2 en la GPU con Metal.
/// Mantiene dos buffers de salida para que el envío asíncrono de NDI nunca lea
/// memoria que ya se está sobrescribiendo.
final class UYVYVideoConverter {
    private static let shaderSource = """
    #include <metal_stdlib>
    using namespace metal;

    struct UYVYShaderParams {
        uint width;
        uint height;
        uint pairsPerRow;
        float kr;
        float kg;
        float kb;
    };

    kernel void bgraToUYVY(texture2d<float, access::read> source [[texture(0)]],
                           device uint *destination [[buffer(0)]],
                           constant UYVYShaderParams &params [[buffer(1)]],
                           uint2 position [[thread_position_in_grid]]) {
        if (position.x >= params.pairsPerRow || position.y >= params.height) {
            return;
        }
        uint x0 = position.x * 2u;
        uint x1 = min(x0 + 1u, params.width - 1u);
        float4 c0 = source.read(uint2(x0, position.y));
        float4 c1 = source.read(uint2(x1, position.y));

        float y0 = params.kr * c0.r + params.kg * c0.g + params.kb * c0.b;
        float y1 = params.kr * c1.r + params.kg * c1.g + params.kb * c1.b;
        float cb0 = 0.5f * (c0.b - y0) / (1.0f - params.kb);
        float cb1 = 0.5f * (c1.b - y1) / (1.0f - params.kb);
        float cr0 = 0.5f * (c0.r - y0) / (1.0f - params.kr);
        float cr1 = 0.5f * (c1.r - y1) / (1.0f - params.kr);
        float cb = 0.5f * (cb0 + cb1);
        float cr = 0.5f * (cr0 + cr1);

        uint luma0 = uint(clamp(floor((16.0f + 219.0f * y0) + 0.5f), 0.0f, 255.0f));
        uint luma1 = uint(clamp(floor((16.0f + 219.0f * y1) + 0.5f), 0.0f, 255.0f));
        uint chromaU = uint(clamp(floor((128.0f + 224.0f * cb) + 0.5f), 0.0f, 255.0f));
        uint chromaV = uint(clamp(floor((128.0f + 224.0f * cr) + 0.5f), 0.0f, 255.0f));

        destination[position.y * params.pairsPerRow + position.x] =
            chromaU | (luma0 << 8u) | (chromaV << 16u) | (luma1 << 24u);
    }
    """

    private let device: MTLDevice
    private let commandQueue: MTLCommandQueue
    private let pipelineState: MTLComputePipelineState
    private var textureCache: CVMetalTextureCache?
    private var outputBuffers: [MTLBuffer?] = [nil, nil]
    private var slotIndex = 0

    init?() {
        guard let device = MTLCreateSystemDefaultDevice(),
              let commandQueue = device.makeCommandQueue() else {
            return nil
        }
        do {
            let library = try device.makeLibrary(source: Self.shaderSource, options: nil)
            guard let function = library.makeFunction(name: "bgraToUYVY") else { return nil }
            self.pipelineState = try device.makeComputePipelineState(function: function)
        } catch {
            return nil
        }
        let status = CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, device, nil, &textureCache)
        guard status == kCVReturnSuccess, textureCache != nil else { return nil }
        self.device = device
        self.commandQueue = commandQueue
    }

    func convertNext(pixelBuffer: CVPixelBuffer, width: Int, height: Int) -> (buffer: MTLBuffer, stride: Int)? {
        guard width > 0, height > 0, let cache = textureCache else { return nil }
        let pairsPerRow = (width + 1) / 2
        let stride = pairsPerRow * 4
        let requiredLength = stride * height
        let slot = slotIndex
        var output = outputBuffers[slot]
        if output == nil || output!.length < requiredLength {
            guard let created = device.makeBuffer(length: requiredLength, options: .storageModeShared) else { return nil }
            output = created
            outputBuffers[slot] = created
        }
        guard let outputBuffer = output else { return nil }

        var cvTexture: CVMetalTexture?
        let status = CVMetalTextureCacheCreateTextureFromImage(
            kCFAllocatorDefault,
            cache,
            pixelBuffer,
            nil,
            .bgra8Unorm,
            width,
            height,
            0,
            &cvTexture
        )
        guard status == kCVReturnSuccess, let cvTexture, let sourceTexture = CVMetalTextureGetTexture(cvTexture) else {
            return nil
        }
        guard let commandBuffer = commandQueue.makeCommandBuffer(),
              let encoder = commandBuffer.makeComputeCommandEncoder() else {
            return nil
        }
        encoder.setComputePipelineState(pipelineState)
        encoder.setTexture(sourceTexture, index: 0)
        encoder.setBuffer(outputBuffer, offset: 0, index: 0)
        // BT.709 con rango limitado, igual que el emisor de Windows y el valor
        // predeterminado de los receptores NDI para SDR en HD.
        var params = UYVYShaderParams(
            width: UInt32(width),
            height: UInt32(height),
            pairsPerRow: UInt32(pairsPerRow),
            kr: 0.2126,
            kg: 0.7152,
            kb: 0.0722
        )
        encoder.setBytes(&params, length: MemoryLayout<UYVYShaderParams>.stride, index: 1)
        let threadgroup = MTLSize(width: 16, height: 16, depth: 1)
        let grid = MTLSize(width: pairsPerRow, height: height, depth: 1)
        encoder.dispatchThreadgroups(grid, threadsPerThreadgroup: threadgroup)
        encoder.endEncoding()
        commandBuffer.commit()
        commandBuffer.waitUntilCompleted()
        guard commandBuffer.status == .completed else { return nil }
        slotIndex = 1 - slot
        return (outputBuffer, stride)
    }
}
