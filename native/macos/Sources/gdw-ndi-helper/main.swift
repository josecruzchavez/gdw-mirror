import AppKit
import ScreenCaptureKit
import CoreVideo
import CoreMedia
import CoreGraphics
import CNDI
import AVFoundation
import CoreImage
import CoreAudio

func emit(_ object: [String: Any]) {
    guard let data = try? JSONSerialization.data(withJSONObject: object) else { return }
    FileHandle.standardOutput.write(data)
    FileHandle.standardOutput.write(Data([0x0A]))
}

var retainedStream: SCStream?
var retainedOutput: AnyObject?

func emitError(_ message: String, code: Int32 = 1) -> Never {
    emit(["type": "error", "error": message])
    exit(code)
}

func hostName() -> String {
    let name = Host.current().localizedName ?? ProcessInfo.processInfo.hostName
    return name.replacingOccurrences(of: ".local", with: "")
}

func parseOption(_ name: String) -> String? {
    let args = CommandLine.arguments
    if let index = args.firstIndex(of: name), index + 1 < args.count {
        return args[index + 1]
    }
    return nil
}

func activeDisplays() -> [[String: Any]] {
    var count: UInt32 = 0
    guard CGGetActiveDisplayList(0, nil, &count) == .success else { return [] }
    var ids = [CGDirectDisplayID](repeating: 0, count: Int(count))
    guard CGGetActiveDisplayList(count, &ids, &count) == .success else { return [] }
    return ids.map { id in
        let bounds = CGDisplayBounds(id)
        let mode = CGDisplayCopyDisplayMode(id)
        let pixelWidth = mode?.pixelWidth ?? Int(bounds.width)
        let pixelHeight = mode?.pixelHeight ?? Int(bounds.height)
        let name = NSScreen.screens.first(where: {
            ($0.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber)?.uint32Value == id
        })?.localizedName ?? "Pantalla"
        return [
            "id": Int(id),
            "name": name,
            "width": pixelWidth,
            "height": pixelHeight,
        ]
    }
}

func runDisplays() {
    emit(["type": "displays", "displays": activeDisplays()])
}

func runDiscover() {
    guard cndi_initialize() != 0 else { emitError("No se pudo inicializar NDI") }
    guard let finder = cndi_find_open() else { emitError("No se pudo iniciar el descubrimiento NDI") }
    var lastSignature = ""
    var running = true
    signal(SIGTERM) { _ in exit(0) }
    signal(SIGINT) { _ in exit(0) }
    DispatchQueue.global().async {
        while readLine() != nil {}
        running = false
    }
    while running {
        var sourcesPointer: UnsafeMutablePointer<CNDISource>?
        var count: Int32 = 0
        if cndi_find_poll(finder, &sourcesPointer, &count, 500) != 0, let pointer = sourcesPointer {
            var list: [[String: String]] = []
            for index in 0..<Int(count) {
                let source = pointer[index]
                let name = source.name.map { String(cString: $0) } ?? ""
                let url = source.url.map { String(cString: $0) } ?? ""
                list.append(["name": name, "url": url])
            }
            cndi_free_sources(pointer, count)
            let signature = list.map { "\($0["name"] ?? "")|\($0["url"] ?? "")" }.joined(separator: "\n")
            if signature != lastSignature {
                lastSignature = signature
                emit(["type": "sources", "sources": list])
            }
        }
    }
    cndi_find_close(finder)
    cndi_shutdown()
}

final class CaptureSender: NSObject, SCStreamOutput, SCStreamDelegate {
    private let sender: UnsafeMutableRawPointer
    private let width: Int
    private let height: Int
    private let fps: Int
    private let queue = DispatchQueue(label: "mx.gdw.ndi.capture", qos: .userInteractive)
    private let audioQueue = DispatchQueue(label: "mx.gdw.ndi.audio", qos: .userInteractive)
    private var frames = 0
    private var lastStats = Date()
    private var audioCallbacks = 0

    init(sender: UnsafeMutableRawPointer, width: Int, height: Int, fps: Int) {
        self.sender = sender
        self.width = width
        self.height = height
        self.fps = fps
    }

    var captureQueue: DispatchQueue { queue }
    var sampleAudioQueue: DispatchQueue { audioQueue }

    func stream(_ stream: SCStream, didOutputSampleBuffer sampleBuffer: CMSampleBuffer, of type: SCStreamOutputType) {
        if type == .audio {
            handleAudio(sampleBuffer)
            return
        }
        guard type == .screen, CMSampleBufferDataIsReady(sampleBuffer),
              let imageBuffer = CMSampleBufferGetImageBuffer(sampleBuffer) else { return }
        CVPixelBufferLockBaseAddress(imageBuffer, .readOnly)
        defer { CVPixelBufferUnlockBaseAddress(imageBuffer, .readOnly) }
        guard let base = CVPixelBufferGetBaseAddress(imageBuffer) else { return }
        let xres = CVPixelBufferGetWidth(imageBuffer)
        let yres = CVPixelBufferGetHeight(imageBuffer)
        let stride = CVPixelBufferGetBytesPerRow(imageBuffer)
        cndi_send_frame(sender, base.assumingMemoryBound(to: UInt8.self), Int32(xres), Int32(yres),
                        Int32(stride), Int32(fps), 1, Int64.max)
        frames += 1
        let now = Date()
        let elapsed = now.timeIntervalSince(lastStats)
        if elapsed >= 1 {
            let fpsMeasured = Double(frames) / elapsed
            let connections = cndi_send_connections(sender, 0)
            emit([
                "type": "stats",
                "fps": (fpsMeasured * 10).rounded() / 10,
                "width": xres,
                "height": yres,
                "connections": Int(connections),
                "bytesPerRow": stride,
            ])
            frames = 0
            lastStats = now
        }
    }

    private func handleAudio(_ sampleBuffer: CMSampleBuffer) {
        guard CMSampleBufferDataIsReady(sampleBuffer),
              let formatDescription = CMSampleBufferGetFormatDescription(sampleBuffer),
              let asbdPointer = CMAudioFormatDescriptionGetStreamBasicDescription(formatDescription) else { return }
        let asbd = asbdPointer.pointee
        let channels = Int(asbd.mChannelsPerFrame)
        let samples = CMSampleBufferGetNumSamples(sampleBuffer)
        guard channels > 0, samples > 0, asbd.mFormatFlags & kAudioFormatFlagIsFloat != 0 else { return }
        let listPointer = AudioBufferList.allocate(maximumBuffers: channels)
        defer { free(listPointer.unsafeMutablePointer) }
        var blockBuffer: CMBlockBuffer?
        let listSize = MemoryLayout<AudioBufferList>.size + (channels - 1) * MemoryLayout<AudioBuffer>.size
        let status = CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(
            sampleBuffer,
            bufferListSizeNeededOut: nil,
            bufferListOut: listPointer.unsafeMutablePointer,
            bufferListSize: listSize,
            blockBufferAllocator: nil,
            blockBufferMemoryAllocator: nil,
            flags: 0,
            blockBufferOut: &blockBuffer
        )
        guard status == noErr else { return }
        let buffers = UnsafeMutableAudioBufferListPointer(listPointer.unsafeMutablePointer)
        let sampleRate = Int32(asbd.mSampleRate)
        if buffers.count == 1, Int(buffers[0].mNumberChannels) == channels,
           let data = buffers[0].mData?.assumingMemoryBound(to: Float.self) {
            cndi_send_audio(sender, data, sampleRate, Int32(channels), Int32(samples))
        } else {
            var interleaved = [Float](repeating: 0, count: samples * channels)
            for ch in 0..<min(channels, buffers.count) {
                guard let data = buffers[ch].mData?.assumingMemoryBound(to: Float.self) else { continue }
                for index in 0..<samples {
                    interleaved[index * channels + ch] = data[index]
                }
            }
            interleaved.withUnsafeBufferPointer { pointer in
                if let base = pointer.baseAddress {
                    cndi_send_audio(sender, base, sampleRate, Int32(channels), Int32(samples))
                }
            }
        }
        audioCallbacks += 1
        if audioCallbacks == 1 || audioCallbacks % 200 == 0 {
            emit(["type": "stats", "audioFrames": audioCallbacks, "sampleRate": Int(asbd.mSampleRate), "channels": channels])
        }
    }

    func stream(_ stream: SCStream, didStopWithError error: Error) {
        emitError("La captura se detuvo: \(error.localizedDescription)")
    }
}

func runSend() {
    guard let displayIDString = parseOption("--display-id"), let displayID = UInt32(displayIDString) else {
        emitError("Falta --display-id")
    }
    guard cndi_initialize() != 0 else { emitError("No se pudo inicializar NDI") }
    let sourceLabel = parseOption("--source-name") ?? "GDW Mirror"
    guard let sender = cndi_send_open(sourceLabel) else { emitError("No se pudo crear el emisor NDI (¿ya hay otra instancia de GDW Mirror compartiendo?)") }
    guard let ndiNamePointer = cndi_send_name(sender) else { emitError("No se obtuvo nombre NDI") }
    let sourceName = String(cString: ndiNamePointer)
    let fps = max(1, Int(parseOption("--fps") ?? "30") ?? 30)
    let scaleMode = (parseOption("--scale") ?? "native").lowercased()
    let includeAudio = CommandLine.arguments.contains("--audio")

    signal(SIGTERM) { _ in exit(0) }
    signal(SIGINT) { _ in exit(0) }
    DispatchQueue.global().async {
        while let line = readLine() {
            if line.trimmingCharacters(in: .whitespaces).lowercased() == "stop" { exit(0) }
        }
        exit(0)
    }

    Task { @MainActor in
        do {
            let content = try await SCShareableContent.excludingDesktopWindows(false, onScreenWindowsOnly: true)
            guard let display = content.displays.first(where: { $0.displayID == displayID }) else {
                emitError("No se encontró la pantalla \(displayID)")
            }
            let filter = SCContentFilter(display: display, excludingWindows: [])
            let mode = CGDisplayCopyDisplayMode(displayID)
            let nativeWidth = mode?.pixelWidth ?? display.width
            let nativeHeight = mode?.pixelHeight ?? display.height
            func even(_ value: Int) -> Int { max(2, (value / 2) * 2) }
            let captureWidth: Int
            let captureHeight: Int
            switch scaleMode {
            case "logical":
                captureWidth = even(display.width)
                captureHeight = even(display.height)
            case "half":
                captureWidth = even(nativeWidth / 2)
                captureHeight = even(nativeHeight / 2)
            case "hd":
                let factor = min(1920.0 / Double(nativeWidth), 1080.0 / Double(nativeHeight), 1.0)
                captureWidth = even(Int((Double(nativeWidth) * factor).rounded()))
                captureHeight = even(Int((Double(nativeHeight) * factor).rounded()))
            default:
                captureWidth = even(nativeWidth)
                captureHeight = even(nativeHeight)
            }
            let configuration = SCStreamConfiguration()
            configuration.width = captureWidth
            configuration.height = captureHeight
            configuration.minimumFrameInterval = CMTime(value: 1, timescale: CMTimeScale(fps))
            configuration.queueDepth = 5
            configuration.pixelFormat = kCVPixelFormatType_32BGRA
            configuration.capturesAudio = includeAudio
            configuration.sampleRate = 48000
            configuration.channelCount = 2
            configuration.excludesCurrentProcessAudio = false
            configuration.showsCursor = true
            configuration.scalesToFit = false

            let output = CaptureSender(sender: sender, width: captureWidth, height: captureHeight, fps: fps)
            let stream = SCStream(filter: filter, configuration: configuration, delegate: output)
            try stream.addStreamOutput(output, type: .screen, sampleHandlerQueue: output.captureQueue)
            if includeAudio {
                try stream.addStreamOutput(output, type: .audio, sampleHandlerQueue: output.sampleAudioQueue)
            }
            retainedOutput = output
            retainedStream = stream
            try await stream.startCapture()
            emit([
                "type": "started",
                "source": sourceName,
                "displayId": Int(displayID),
                "width": captureWidth,
                "height": captureHeight,
                "fps": fps,
                "scale": scaleMode,
                "audio": includeAudio,
            ])
        } catch {
            emitError("No se pudo iniciar la captura: \(error.localizedDescription)")
        }
    }
    dispatchMain()
}

final class HUDButton: NSButton {
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
}

final class ViewerOverlay: NSView {
    private let titleLabel = NSTextField(labelWithString: "")
    private let infoLabel = NSTextField(labelWithString: "")
    private let minButton = HUDButton(title: "Min", target: nil, action: nil)
    private let maxButton = HUDButton(title: "Max", target: nil, action: nil)
    private let topButton = HUDButton(title: "Siempre visible", target: nil, action: nil)
    private let fullButton = HUDButton(title: "Pantalla completa", target: nil, action: nil)
    private let muteButton = HUDButton(title: "Silenciar", target: nil, action: nil)
    private let closeButton = HUDButton(title: "Cerrar", target: nil, action: nil)
    private var hideWorkItem: DispatchWorkItem?

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
        layer?.backgroundColor = NSColor(calibratedRed: 0.03, green: 0.035, blue: 0.05, alpha: 0.82).cgColor
        titleLabel.textColor = .white
        titleLabel.font = .systemFont(ofSize: 12.5, weight: .semibold)
        titleLabel.lineBreakMode = .byTruncatingTail
        titleLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        infoLabel.textColor = NSColor(calibratedWhite: 0.78, alpha: 1)
        infoLabel.font = .monospacedSystemFont(ofSize: 11.5, weight: .regular)
        [minButton, maxButton, topButton, fullButton, muteButton, closeButton].forEach { button in
            button.bezelStyle = .rounded
            button.controlSize = .small
            button.font = .systemFont(ofSize: 11.5)
            button.target = self
        }
        minButton.action = #selector(onMin)
        maxButton.action = #selector(onMax)
        topButton.action = #selector(onTop)
        fullButton.action = #selector(onFull)
        muteButton.action = #selector(onMute)
        closeButton.action = #selector(onClose)
        let spacer = NSView()
        spacer.setContentHuggingPriority(.defaultLow, for: .horizontal)
        let stack = NSStackView(views: [titleLabel, infoLabel, spacer, minButton, maxButton, topButton, fullButton, muteButton, closeButton])
        stack.orientation = .horizontal
        stack.alignment = .centerY
        stack.spacing = 8
        stack.edgeInsets = NSEdgeInsets(top: 4, left: 12, bottom: 4, right: 12)
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: trailingAnchor),
            stack.topAnchor.constraint(equalTo: topAnchor),
            stack.bottomAnchor.constraint(equalTo: bottomAnchor),
        ])
    }

    required init?(coder: NSCoder) { fatalError() }

    override func hitTest(_ point: NSPoint) -> NSView? {
        let hit = super.hitTest(point)
        if hit is NSButton { return hit }
        return nil
    }

    func setSource(_ name: String) {
        titleLabel.stringValue = name.isEmpty ? "GDW Mirror · NDI" : name
    }

    func updateStats(fps: Double, width: Int, height: Int, audio: Bool, network: String) {
        let fpsText = String(format: "%.0f", fps)
        infoLabel.stringValue = "\(width)×\(height) · \(fpsText) fps" + (audio ? " · audio" : "") + " · \(network)"
    }

    func refreshButtons() {
        if let win = window as? ViewerWindow {
            topButton.title = win.alwaysOnTop ? "Siempre visible ✓" : "Siempre visible"
            fullButton.title = win.fullscreenMode ? "Salir de pantalla completa" : "Pantalla completa"
            maxButton.title = win.maximizedMode ? "Restaurar" : "Max"
        }
        muteButton.title = viewerAudio.isMuted ? "Activar audio" : "Silenciar"
    }

    func hideNow() {
        hideWorkItem?.cancel()
        alphaValue = 0
        isHidden = true
    }

    func showForAWhile() {
        if let win = window as? ViewerWindow, win.fullscreenMode {
            hideNow()
            return
        }
        refreshButtons()
        isHidden = false
        alphaValue = 1
        hideWorkItem?.cancel()
        let item = DispatchWorkItem { [weak self] in
            guard let self else { return }
            NSAnimationContext.runAnimationGroup({ context in
                context.duration = 0.25
                self.animator().alphaValue = 0
            }, completionHandler: { [weak self] in
                if self?.alphaValue == 0 { self?.isHidden = true }
            })
        }
        hideWorkItem = item
        DispatchQueue.main.asyncAfter(deadline: .now() + 2.6, execute: item)
    }

    @objc private func onMin() {
        (window as? ViewerWindow)?.minimizeWindow()
    }

    @objc private func onMax() {
        (window as? ViewerWindow)?.toggleMaximizeMode()
        showForAWhile()
    }

    @objc private func onTop() {
        (window as? ViewerWindow)?.toggleAlwaysOnTop()
        showForAWhile()
    }

    @objc private func onFull() {
        (window as? ViewerWindow)?.toggleFullscreenMode()
        showForAWhile()
    }

    @objc private func onMute() {
        viewerAudio.toggleMute()
        showForAWhile()
    }

    @objc private func onClose() {
        NSApplication.shared.terminate(nil)
    }
}

final class FrameView: NSView {
    weak var overlay: ViewerOverlay?
    private var hoverTracking: NSTrackingArea?
    private var fullscreenHint: NSTextField?
    private var hintWorkItem: DispatchWorkItem?
    private var reconnectLabel: NSTextField?
    private var resizeInfo: (left: Bool, right: Bool, top: Bool, bottom: Bool, startFrame: NSRect, startMouse: NSPoint)?
    var videoAspectRatio: CGFloat = 16.0 / 9.0
    private var lastImage: CGImage?
    private var endedView: NSView?
    private var endedShown = false

    func setVideoImage(_ image: CGImage) {
        lastImage = image
        layer?.contents = image
    }

    func showEnded() {
        guard !endedShown else { return }
        endedShown = true
        hideReconnectNotice()
        overlay?.hideNow()
        if let image = lastImage {
            let ciImage = CIImage(cgImage: image)
            if let filter = CIFilter(name: "CIGaussianBlur") {
                filter.setValue(ciImage, forKey: kCIInputImageKey)
                filter.setValue(18.0, forKey: kCIInputRadiusKey)
                if let output = filter.outputImage?.cropped(to: ciImage.extent) {
                    let context = CIContext()
                    if let blurred = context.createCGImage(output, from: ciImage.extent) {
                        layer?.contents = blurred
                    }
                }
            }
        }
        let container = NSView(frame: bounds)
        container.autoresizingMask = [.width, .height]
        container.wantsLayer = true
        container.layer?.backgroundColor = NSColor(calibratedWhite: 0, alpha: 0.48).cgColor
        let symbol = NSImageView()
        symbol.image = NSImage(systemSymbolName: "rectangle.on.rectangle.slash", accessibilityDescription: nil)?
            .withSymbolConfiguration(NSImage.SymbolConfiguration(pointSize: 54, weight: .regular))
        symbol.contentTintColor = .white
        symbol.imageScaling = .scaleProportionallyUpOrDown
        symbol.translatesAutoresizingMaskIntoConstraints = false
        symbol.widthAnchor.constraint(equalToConstant: 84).isActive = true
        symbol.heightAnchor.constraint(equalToConstant: 84).isActive = true
        let logo = NSTextField(labelWithString: "GDW Mirror")
        logo.font = .systemFont(ofSize: 26, weight: .bold)
        logo.textColor = .white
        logo.alignment = .center
        let message = NSTextField(labelWithString: "La conexión con la transmisión ya no existe")
        message.font = .systemFont(ofSize: 15, weight: .medium)
        message.textColor = NSColor(calibratedWhite: 0.88, alpha: 1)
        message.alignment = .center
        let hint = NSTextField(labelWithString: "Pulsa Esc para cerrar")
        hint.font = .systemFont(ofSize: 12)
        hint.textColor = NSColor(calibratedWhite: 0.6, alpha: 1)
        hint.alignment = .center
        let stack = NSStackView(views: [symbol, logo, message, hint])
        stack.orientation = .vertical
        stack.alignment = .centerX
        stack.spacing = 10
        stack.translatesAutoresizingMaskIntoConstraints = false
        container.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.centerXAnchor.constraint(equalTo: container.centerXAnchor),
            stack.centerYAnchor.constraint(equalTo: container.centerYAnchor),
        ])
        addSubview(container)
        endedView = container
    }

    func showReconnectNotice() {
        if reconnectLabel == nil {
            let label = NSTextField(labelWithString: "Reconectando con la transmisión…")
            label.font = .systemFont(ofSize: 14, weight: .semibold)
            label.textColor = .white
            label.alignment = .center
            label.wantsLayer = true
            label.layer?.backgroundColor = NSColor(calibratedWhite: 0.02, alpha: 0.85).cgColor
            label.layer?.cornerRadius = 10
            label.translatesAutoresizingMaskIntoConstraints = false
            addSubview(label)
            NSLayoutConstraint.activate([
                label.centerXAnchor.constraint(equalTo: centerXAnchor),
                label.centerYAnchor.constraint(equalTo: centerYAnchor),
                label.widthAnchor.constraint(equalToConstant: 300),
                label.heightAnchor.constraint(equalToConstant: 42),
            ])
            reconnectLabel = label
        }
        reconnectLabel?.isHidden = false
    }

    func hideReconnectNotice() {
        reconnectLabel?.isHidden = true
    }

    func showFullscreenHint() {
        if fullscreenHint == nil {
            let label = NSTextField(labelWithString: "Para salir de pantalla completa, pulsa Esc")
            label.font = .systemFont(ofSize: 13, weight: .medium)
            label.textColor = .white
            label.alignment = .center
            label.wantsLayer = true
            label.layer?.backgroundColor = NSColor(calibratedWhite: 0.02, alpha: 0.82).cgColor
            label.layer?.cornerRadius = 9
            label.translatesAutoresizingMaskIntoConstraints = false
            addSubview(label)
            NSLayoutConstraint.activate([
                label.centerXAnchor.constraint(equalTo: centerXAnchor),
                label.bottomAnchor.constraint(equalTo: bottomAnchor, constant: -34),
                label.heightAnchor.constraint(equalToConstant: 34),
                label.widthAnchor.constraint(equalToConstant: 340),
            ])
            fullscreenHint = label
        }
        guard let label = fullscreenHint else { return }
        hintWorkItem?.cancel()
        label.alphaValue = 1
        label.isHidden = false
        let item = DispatchWorkItem { [weak self] in
            guard let self, let label = self.fullscreenHint else { return }
            NSAnimationContext.runAnimationGroup({ context in
                context.duration = 0.35
                label.animator().alphaValue = 0
            }, completionHandler: { [weak self] in
                if self?.fullscreenHint?.alphaValue == 0 { self?.fullscreenHint?.isHidden = true }
            })
        }
        hintWorkItem = item
        DispatchQueue.main.asyncAfter(deadline: .now() + 3.2, execute: item)
    }

    func hideFullscreenHint() {
        hintWorkItem?.cancel()
        fullscreenHint?.isHidden = true
    }
    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let existing = hoverTracking { removeTrackingArea(existing) }
        let area = NSTrackingArea(rect: bounds, options: [.mouseMoved, .activeAlways, .inVisibleRect], owner: self, userInfo: nil)
        addTrackingArea(area)
        hoverTracking = area
    }

    override func mouseMoved(with event: NSEvent) {
        if (window as? ViewerWindow)?.fullscreenMode != true {
            overlay?.showForAWhile()
            let point = convert(event.locationInWindow, from: nil)
            let flags = edgeFlags(at: point)
            if flags.0 || flags.1 { NSCursor.resizeLeftRight.set() }
            else if flags.2 || flags.3 { NSCursor.resizeUpDown.set() }
            else { NSCursor.arrow.set() }
        }
    }
    private func edgeFlags(at point: NSPoint) -> (Bool, Bool, Bool, Bool) {
        let edge: CGFloat = 9
        let size = bounds.size
        return (point.x <= edge, point.x >= size.width - edge, point.y <= edge, point.y >= size.height - edge)
    }

    override func mouseDown(with event: NSEvent) {
        if event.clickCount == 2 {
            (window as? ViewerWindow)?.toggleFullscreenMode()
            return
        }
        let point = convert(event.locationInWindow, from: nil)
        let flags = edgeFlags(at: point)
        if (flags.0 || flags.1 || flags.2 || flags.3), let window, !((window as? ViewerWindow)?.fullscreenMode ?? false) {
            resizeInfo = (flags.0, flags.1, flags.2, flags.3, window.frame, NSEvent.mouseLocation)
            return
        }
        window?.performDrag(with: event)
    }

    override func mouseDragged(with event: NSEvent) {
        guard let info = resizeInfo, let window else { return }
        let current = NSEvent.mouseLocation
        let dx = current.x - info.startMouse.x
        let dy = current.y - info.startMouse.y
        let aspect = videoAspectRatio > 0.1 ? videoAspectRatio : 16.0 / 9.0
        let hasHorizontal = info.left || info.right
        let hasVertical = info.top || info.bottom
        var width = info.startFrame.width
        var height = info.startFrame.height
        if hasHorizontal && (!hasVertical || abs(dx) >= abs(dy)) {
            width = info.right ? info.startFrame.width + dx : info.startFrame.width - dx
        } else if hasVertical {
            height = info.bottom ? info.startFrame.height - dy : info.startFrame.height + dy
        }
        width = max(320, width)
        height = width / aspect
        if height < 180 {
            height = 180
            width = height * aspect
        }
        var originX = info.startFrame.minX
        var originY = info.startFrame.minY
        if info.right {
            originX = info.startFrame.minX
        } else if info.left {
            originX = info.startFrame.maxX - width
        } else {
            originX = info.startFrame.minX
        }
        if info.bottom {
            originY = info.startFrame.maxY - height
        } else if info.top {
            originY = info.startFrame.minY
        } else {
            originY = info.startFrame.maxY - height
        }
        if hasVertical && !hasHorizontal {
            originX = info.startFrame.minX
        }
        window.setFrame(NSRect(x: originX, y: originY, width: width, height: height), display: true)
    }

    override func mouseUp(with event: NSEvent) {
        resizeInfo = nil
    }
    override func rightMouseDown(with event: NSEvent) {
        guard let win = window as? ViewerWindow else { return }
        let menu = NSMenu()
        let minItem = NSMenuItem(title: "Minimizar", action: #selector(ViewerWindow.minimizeAction), keyEquivalent: "m")
        minItem.keyEquivalentModifierMask = [.command]
        minItem.target = win
        menu.addItem(minItem)
        let maxItem = NSMenuItem(title: win.maximizedMode ? "Restaurar" : "Maximizar", action: #selector(ViewerWindow.maximizeAction), keyEquivalent: "")
        maxItem.target = win
        menu.addItem(maxItem)
        let top = NSMenuItem(title: "Siempre visible", action: #selector(ViewerWindow.toggleAlwaysOnTopAction), keyEquivalent: "t")
        top.target = win
        top.state = win.alwaysOnTop ? .on : .off
        menu.addItem(top)
        let full = NSMenuItem(title: "Pantalla completa", action: #selector(ViewerWindow.toggleFullscreenAction), keyEquivalent: "f")
        full.target = win
        full.state = win.fullscreenMode ? .on : .off
        menu.addItem(full)
        let mute = NSMenuItem(title: "Silenciar audio", action: #selector(ViewerWindow.toggleMuteAction), keyEquivalent: "m")
        mute.target = win
        mute.state = viewerAudio.isMuted ? .on : .off
        menu.addItem(mute)
        menu.addItem(NSMenuItem.separator())
        let close = NSMenuItem(title: "Cerrar", action: #selector(ViewerWindow.closeAction), keyEquivalent: "\u{1b}")
        close.target = win
        menu.addItem(close)
        NSMenu.popUpContextMenu(menu, with: event, for: self)
    }
    override func keyDown(with event: NSEvent) {
        guard let win = window as? ViewerWindow else { return }
        if event.keyCode == 53 {
            if win.fullscreenMode {
                win.toggleFullscreenMode()
                overlay?.showForAWhile()
            } else {
                NSApplication.shared.terminate(nil)
            }
            return
        }
        if event.modifierFlags.contains(.command), event.charactersIgnoringModifiers?.lowercased() == "m" {
            win.minimizeWindow()
            return
        }
        switch event.charactersIgnoringModifiers?.lowercased() {
        case "f": win.toggleFullscreenMode(); overlay?.showForAWhile()
        case "t": win.toggleAlwaysOnTop(); overlay?.showForAWhile()
        case "m": viewerAudio.toggleMute(); overlay?.showForAWhile()
        default: super.keyDown(with: event)
        }
    }
}

final class ViewerWindow: NSWindow {
    private var savedFrame: NSRect?
    private var maximizedSavedFrame: NSRect?
    private(set) var fullscreenMode = false
    private(set) var maximizedMode = false
    private(set) var alwaysOnTop = false
    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { true }
    var onFullscreenChange: ((Bool) -> Void)?

    func toggleFullscreenMode() {
        if fullscreenMode, let savedFrame {
            setFrame(savedFrame, display: true)
            self.savedFrame = nil
            fullscreenMode = false
            isMovableByWindowBackground = true
            level = alwaysOnTop ? .floating : .normal
            NSApp.presentationOptions = []
            makeKeyAndOrderFront(nil)
            NSApp.activate(ignoringOtherApps: true)
            onFullscreenChange?(false)
        } else {
            savedFrame = frame
            fullscreenMode = true
            isMovableByWindowBackground = false
            if let screen = screen ?? NSScreen.main {
                setFrame(screen.frame, display: true)
            }
            level = .floating
            NSApp.presentationOptions = [.autoHideMenuBar, .autoHideDock]
            makeKeyAndOrderFront(nil)
            NSApp.activate(ignoringOtherApps: true)
            onFullscreenChange?(true)
        }
    }

    func toggleAlwaysOnTop() {
        alwaysOnTop.toggle()
        if !fullscreenMode { level = alwaysOnTop ? .floating : .normal }
    }

    func minimizeWindow() {
        miniaturize(nil)
    }

    func toggleMaximizeMode() {
        if fullscreenMode { return }
        if maximizedMode, let saved = maximizedSavedFrame {
            setFrame(saved, display: true)
            maximizedSavedFrame = nil
            maximizedMode = false
        } else {
            maximizedSavedFrame = frame
            maximizedMode = true
            if let screen = screen ?? NSScreen.main {
                setFrame(screen.visibleFrame, display: true)
            }
        }
    }

    @objc func toggleFullscreenAction() { toggleFullscreenMode() }
    @objc func toggleAlwaysOnTopAction() { toggleAlwaysOnTop() }
    @objc func toggleMuteAction() { viewerAudio.toggleMute() }
    @objc func minimizeAction() { minimizeWindow() }
    @objc func maximizeAction() { toggleMaximizeMode() }
    @objc func closeAction() { NSApplication.shared.terminate(nil) }
}

final class ViewerDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate {
    var window: NSWindow?
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
    func windowWillClose(_ notification: Notification) { NSApplication.shared.terminate(nil) }
}

func runProcess(_ path: String, _ args: [String]) -> String {
    let process = Process()
    process.executableURL = URL(fileURLWithPath: path)
    process.arguments = args
    let pipe = Pipe()
    process.standardOutput = pipe
    process.standardError = Pipe()
    do {
        try process.run()
        let data = pipe.fileHandleForReading.readDataToEndOfFile()
        process.waitUntilExit()
        return String(data: data, encoding: .utf8) ?? ""
    } catch {
        return ""
    }
}

func firstMatch(_ pattern: String, in text: String) -> String? {
    guard let regex = try? NSRegularExpression(pattern: pattern) else { return nil }
    let range = NSRange(text.startIndex..., in: text)
    guard let match = regex.firstMatch(in: text, options: [], range: range),
          match.numberOfRanges > 1,
          let captureRange = Range(match.range(at: 1), in: text) else { return nil }
    return String(text[captureRange])
}

func currentNetworkSummary() -> String {
    let route = runProcess("/sbin/route", ["-n", "get", "default"])
    guard let iface = firstMatch("interface:\\s*(\\S+)", in: route) else { return "Red desconocida" }
    let ports = runProcess("/usr/sbin/networksetup", ["-listallhardwareports"])
    var portName = ""
    for block in ports.components(separatedBy: "\n\n") {
        if firstMatch("Device:\\s*(\\S+)", in: block) == iface {
            portName = firstMatch("Hardware Port:\\s*(.*)", in: block) ?? ""
            break
        }
    }
    if portName.lowercased().contains("wi-fi") {
        let info = runProcess("/usr/sbin/system_profiler", ["SPAirPortDataType"])
        if let rate = firstMatch("Transmit Rate:\\s*(\\d+)", in: info) {
            return "Wi-Fi · \(rate) Mbps"
        }
        return "Wi-Fi"
    }
    let config = runProcess("/sbin/ifconfig", [iface])
    if let speed = firstMatch("media:.*?\\((\\d+)", in: config) {
        return "Ethernet · \(speed) Mbps"
    }
    return portName.isEmpty ? "Ethernet" : "Ethernet (\(portName))"
}

final class ViewerAudioPlayer: @unchecked Sendable {
    private let lock = NSLock()
    private var engine: AVAudioEngine?
    private var player: AVAudioPlayerNode?
    private var pendingBuffers: [(AVAudioPCMBuffer, Int)] = []
    private var mutedState = false

    var isMuted: Bool {
        lock.lock(); defer { lock.unlock() }
        return mutedState
    }

    func toggleMute() {
        lock.lock()
        mutedState.toggle()
        let value: Float = mutedState ? 0 : 1
        lock.unlock()
        DispatchQueue.main.async { [weak self] in
            self?.player?.volume = value
            if self?.player == nil { self?.ensureEngineOnMain() }
        }
    }

    private func ensureEngineOnMain() {
        guard engine == nil else { return }
        let newEngine = AVAudioEngine()
        let newPlayer = AVAudioPlayerNode()
        newEngine.attach(newPlayer)
        if let format = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: 48000, channels: 2, interleaved: false) {
            newEngine.connect(newPlayer, to: newEngine.mainMixerNode, format: format)
            newPlayer.volume = isMuted ? 0 : 1
            do {
                try newEngine.start()
                newPlayer.play()
                engine = newEngine
                player = newPlayer
            } catch {
                engine = nil
                player = nil
            }
        }
    }

    func enqueue(planarData: UnsafePointer<Float>, channelStrideBytes: Int, sampleRate: Int, channels: Int, samples: Int) {
        guard sampleRate > 0, channels > 0, samples > 0 else { return }
        guard let format = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: Double(sampleRate),
                                         channels: AVAudioChannelCount(channels), interleaved: false),
              let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: AVAudioFrameCount(samples)) else { return }
        buffer.frameLength = AVAudioFrameCount(samples)
        guard let destination = buffer.floatChannelData else { return }
        let channelStrideFloats = channelStrideBytes / MemoryLayout<Float>.size
        for ch in 0..<channels {
            let source = planarData.advanced(by: ch * channelStrideFloats)
            memcpy(destination[ch], source, samples * MemoryLayout<Float>.size)
        }
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            self.ensureEngineOnMain()
            if let engine = self.engine, !engine.isRunning {
                try? engine.start()
            }
            self.player?.scheduleBuffer(buffer, at: nil, options: [], completionHandler: nil)
            if self.player?.isPlaying == false { self.player?.play() }
        }
    }
}

let viewerAudio = ViewerAudioPlayer()

func makeCGImage(data: Data, xres: Int, yres: Int, stride: Int) -> CGImage? {
    guard let provider = CGDataProvider(data: data as CFData) else { return nil }
    let colorSpace = CGColorSpaceCreateDeviceRGB()
    let bitmapInfo = CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue)
    return CGImage(width: xres, height: yres, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: stride,
                   space: colorSpace, bitmapInfo: bitmapInfo, provider: provider, decode: nil,
                   shouldInterpolate: false, intent: .defaultIntent)
}

func ndiSourceExists(_ finder: UnsafeMutableRawPointer, name: String) -> Bool {
    var sources: UnsafeMutablePointer<CNDISource>?
    var count: Int32 = 0
    if cndi_find_poll(finder, &sources, &count, 50) != 0, let pointer = sources {
        var found = false
        for index in 0..<Int(count) {
            if let cName = pointer[index].name, String(cString: cName) == name {
                found = true
                break
            }
        }
        cndi_free_sources(pointer, count)
        return found
    }
    return false
}

func runView() {
    let name = parseOption("--name") ?? ""
    let url = parseOption("--url") ?? ""
    guard !name.isEmpty || !url.isEmpty else { emitError("Falta --name o --url") }
    guard cndi_initialize() != 0 else { emitError("No se pudo inicializar NDI") }
    let app = NSApplication.shared
    app.setActivationPolicy(.accessory)
    let delegate = ViewerDelegate()
    app.delegate = delegate

    let window = ViewerWindow(contentRect: NSRect(x: 0, y: 0, width: 960, height: 540),
                              styleMask: [.borderless],
                              backing: .buffered, defer: false)
    window.title = name.isEmpty ? "GDW Mirror · NDI" : "GDW Mirror · \(name)"
    window.isReleasedWhenClosed = false
    window.isOpaque = true
    window.backgroundColor = .black
    window.hasShadow = true
    window.isMovableByWindowBackground = true
    window.acceptsMouseMovedEvents = true
    window.collectionBehavior = [.fullScreenPrimary, .managed]
    window.delegate = delegate
    let view = FrameView(frame: NSRect(x: 0, y: 0, width: 960, height: 540))
    view.wantsLayer = true
    view.layer?.backgroundColor = NSColor.black.cgColor
    view.layer?.contentsGravity = .resizeAspect
    view.layer?.minificationFilter = .trilinear
    view.layer?.magnificationFilter = .linear
    let overlay = ViewerOverlay(frame: .zero)
    overlay.translatesAutoresizingMaskIntoConstraints = false
    overlay.setSource(name)
    overlay.isHidden = true
    view.addSubview(overlay)
    NSLayoutConstraint.activate([
        overlay.leadingAnchor.constraint(equalTo: view.leadingAnchor),
        overlay.trailingAnchor.constraint(equalTo: view.trailingAnchor),
        overlay.topAnchor.constraint(equalTo: view.topAnchor),
        overlay.heightAnchor.constraint(equalToConstant: 40),
    ])
    view.overlay = overlay
    window.onFullscreenChange = { [weak overlay, weak view] isFullscreen in
        if isFullscreen {
            overlay?.hideNow()
            view?.showFullscreenHint()
        } else {
            view?.hideFullscreenHint()
            overlay?.showForAWhile()
        }
    }
    window.contentView = view
    window.center()
    window.makeKeyAndOrderFront(nil)
    window.makeFirstResponder(view)
    delegate.window = window
    app.activate(ignoringOtherApps: true)

    let receiveQueue = DispatchQueue(label: "mx.gdw.ndi.receive", qos: .userInteractive)
    var gotFirstFrame = false
    var frames = 0
    var lastStats = Date()

    receiveQueue.async {
        var info = CNDIVideoFrameInfo()
        var audioInfo = CNDIAudioFrameInfo()
        var currentURL: String? = url.isEmpty ? nil : url
        var audioSeen = false
        let networkInfo = currentNetworkSummary()
        emit(["type": "status", "state": "connecting"])
        DispatchQueue.main.async { view.showReconnectNotice() }
        let finder: UnsafeMutableRawPointer? = name.isEmpty ? nil : cndi_find_open()
        var missingSince: Date?
        while true {
            if let finder {
                let found = ndiSourceExists(finder, name: name)
                if found {
                    missingSince = nil
                } else {
                    if missingSince == nil { missingSince = Date() }
                    if let started = missingSince, Date().timeIntervalSince(started) > 5.0 {
                        cndi_find_close(finder)
                        emit(["type": "status", "state": "ended"])
                        DispatchQueue.main.async { view.showEnded() }
                        return
                    }
                    usleep(250_000)
                    continue
                }
            }
            guard let recv = cndi_recv_open(name.isEmpty ? nil : name, currentURL) else {
                DispatchQueue.main.async { view.showReconnectNotice() }
                emit(["type": "status", "state": "reconnecting"])
                usleep(500_000)
                currentURL = nil
                continue
            }
            var lastVideoDate = Date()
            var lastSourceCheck = Date()
            var gotVideoThisConnection = false
            inner: while true {
                let result = cndi_recv_capture_full(recv, &info, &audioInfo, 200)
                if result < 0 { break inner }
                if Date().timeIntervalSince(lastVideoDate) > 15.0 { break inner }
                if let finder, Date().timeIntervalSince(lastSourceCheck) >= 1.0 {
                    lastSourceCheck = Date()
                    if !ndiSourceExists(finder, name: name) { break inner }
                }
                if result == 3 {
                    audioSeen = true
                    if let audioData = audioInfo.data {
                        viewerAudio.enqueue(planarData: audioData,
                                            channelStrideBytes: Int(audioInfo.channel_stride_in_bytes),
                                            sampleRate: Int(audioInfo.sample_rate),
                                            channels: Int(audioInfo.channels),
                                            samples: Int(audioInfo.samples))
                        cndi_recv_free_audio(recv, audioData)
                    } else {
                        cndi_recv_free_audio(recv, audioInfo.data)
                    }
                    continue
                }
                if result == 0 {
                    if Date().timeIntervalSince(lastVideoDate) > 4.0 { break inner }
                    continue
                }
                if info.data == nil { continue }
                defer { cndi_recv_free_video(recv, info.data) }
                lastVideoDate = Date()
                if !gotVideoThisConnection {
                    gotVideoThisConnection = true
                    DispatchQueue.main.async { view.hideReconnectNotice() }
                    emit(["type": "status", "state": "connected"])
                }
                let xres = Int(info.xres)
                let yres = Int(info.yres)
                let stride = Int(info.line_stride_in_bytes)
                guard xres > 0, yres > 0, stride > 0 else { continue }
                let data = Data(bytes: info.data, count: stride * yres)
                guard let image = makeCGImage(data: data, xres: xres, yres: yres, stride: stride) else { continue }
                DispatchQueue.main.async {
                    view.videoAspectRatio = CGFloat(xres) / CGFloat(yres)
                    view.setVideoImage(image)
                    if !gotFirstFrame {
                        gotFirstFrame = true
                        if let screen = window.screen ?? NSScreen.main {
                            let visible = screen.visibleFrame
                            let maxW = visible.width * 0.85
                            let maxH = visible.height * 0.85
                            let scale = min(1.0, min(maxW / CGFloat(xres), maxH / CGFloat(yres)))
                            let size = NSSize(width: CGFloat(xres) * scale, height: CGFloat(yres) * scale)
                            window.setContentSize(size)
                            window.center()
                        }
                        emit(["type": "started", "name": name, "width": xres, "height": yres])
                    }
                }
                frames += 1
                let now = Date()
                let elapsed = now.timeIntervalSince(lastStats)
                if elapsed >= 2 {
                    let fpsMeasured = Double(frames) / elapsed
                    let roundedFps = (fpsMeasured * 10).rounded() / 10
                    emit([
                        "type": "stats",
                        "fps": roundedFps,
                        "width": xres,
                        "height": yres,
                        "audio": audioSeen,
                        "network": networkInfo,
                    ])
                    DispatchQueue.main.async {
                        overlay.updateStats(fps: fpsMeasured, width: xres, height: yres, audio: audioSeen, network: networkInfo)
                    }
                    frames = 0
                    lastStats = now
                }
            }
            cndi_recv_close(recv)
            DispatchQueue.main.async { view.showReconnectNotice() }
            emit(["type": "status", "state": "reconnecting"])
            currentURL = nil
            usleep(500_000)
        }
    }

    app.run()
    cndi_shutdown()
}

let arguments = CommandLine.arguments
let command = arguments.count > 1 ? arguments[1] : "help"
switch command {
case "displays":
    runDisplays()
case "discover":
    runDiscover()
case "send":
    runSend()
case "view":
    runView()
default:
    emit(["type": "help", "commands": ["displays", "discover", "send --display-id <id>", "view --name <name> --url <url>"]])
}
