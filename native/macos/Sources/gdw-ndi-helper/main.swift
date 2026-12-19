import AppKit
import ScreenCaptureKit
import CoreVideo
import CoreMedia
import CoreGraphics
import CNDI
import AVFoundation
import CoreImage
import CoreAudio
import Darwin

"GDW Mirror".withCString { setprogname($0) }
_ = signal(SIGUSR1, SIG_IGN)

private let emitLock = NSLock()

func emit(_ object: [String: Any]) {
    guard let data = try? JSONSerialization.data(withJSONObject: object) else { return }
    emitLock.lock()
    defer { emitLock.unlock() }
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
    private let uyvyConverter: UYVYVideoConverter?
    private let queue = DispatchQueue(label: "mx.gdw.ndi.capture", qos: .userInteractive)
    private let audioQueue = DispatchQueue(label: "mx.gdw.ndi.audio", qos: .userInteractive)
    private var frames = 0
    private var lastStats = Date()
    private var audioCallbacks = 0

    init(sender: UnsafeMutableRawPointer, width: Int, height: Int, fps: Int, useUYVY: Bool) {
        self.sender = sender
        self.width = width
        self.height = height
        self.fps = fps
        self.uyvyConverter = useUYVY ? UYVYVideoConverter() : nil
    }

    var captureQueue: DispatchQueue { queue }
    var sampleAudioQueue: DispatchQueue { audioQueue }
    var usesUYVY: Bool { uyvyConverter != nil }

    func stream(_ stream: SCStream, didOutputSampleBuffer sampleBuffer: CMSampleBuffer, of type: SCStreamOutputType) {
        if type == .audio {
            handleAudio(sampleBuffer)
            return
        }
        guard type == .screen, CMSampleBufferDataIsReady(sampleBuffer),
              let imageBuffer = CMSampleBufferGetImageBuffer(sampleBuffer) else { return }
        let xres = CVPixelBufferGetWidth(imageBuffer)
        let yres = CVPixelBufferGetHeight(imageBuffer)
        let sentStride: Int
        if let converter = uyvyConverter,
           let converted = converter.convertNext(pixelBuffer: imageBuffer, width: xres, height: yres) {
            cndi_send_frame_uyvy_async(sender, converted.buffer.contents().assumingMemoryBound(to: UInt8.self),
                                       Int32(xres), Int32(yres), Int32(converted.stride),
                                       Int32(fps), 1, Int64.max)
            sentStride = converted.stride
        } else {
            CVPixelBufferLockBaseAddress(imageBuffer, .readOnly)
            defer { CVPixelBufferUnlockBaseAddress(imageBuffer, .readOnly) }
            guard let base = CVPixelBufferGetBaseAddress(imageBuffer) else { return }
            let stride = CVPixelBufferGetBytesPerRow(imageBuffer)
            cndi_send_frame(sender, base.assumingMemoryBound(to: UInt8.self), Int32(xres), Int32(yres),
                            Int32(stride), Int32(fps), 1, Int64.max)
            sentStride = stride
        }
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
                "bytesPerRow": sentStride,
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
    let useUYVY = CommandLine.arguments.contains("--uyvy")
    let excludeMenuBar = CommandLine.arguments.contains("--exclude-menu-bar")
    let hideCursor = CommandLine.arguments.contains("--hide-cursor")
    let showClicks = CommandLine.arguments.contains("--show-clicks")
    let showWindowShadows = !CommandLine.arguments.contains("--no-window-shadows")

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
            if excludeMenuBar, #available(macOS 14.2, *) {
                filter.includeMenuBar = false
            }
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
            configuration.showsCursor = !hideCursor
            configuration.scalesToFit = false
            if #available(macOS 15.0, *) {
                configuration.showMouseClicks = showClicks
            }
            if #available(macOS 14.0, *) {
                configuration.ignoreShadowsDisplay = !showWindowShadows
            }

            let output = CaptureSender(sender: sender, width: captureWidth, height: captureHeight, fps: fps, useUYVY: useUYVY)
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
                "uyvy": output.usesUYVY,
                "excludeMenuBar": excludeMenuBar,
                "showsCursor": !hideCursor,
                "showMouseClicks": showClicks,
                "windowShadows": showWindowShadows,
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

final class ViewerReconnectRequest {
    private let lock = NSLock()
    private var requested = false

    func request() {
        lock.lock()
        requested = true
        lock.unlock()
    }

    func isRequested() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        return requested
    }

    func consume() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        let value = requested
        requested = false
        return value
    }
}

final class ViewerOverlay: NSView {
    private let titleLabel = NSTextField(labelWithString: "")
    private let infoLabel = NSTextField(labelWithString: "")
    private let minButton = HUDButton(title: "", target: nil, action: nil)
    private let maxButton = HUDButton(title: "", target: nil, action: nil)
    private let topButton = HUDButton(title: "", target: nil, action: nil)
    private let fullButton = HUDButton(title: "", target: nil, action: nil)
    private let reconnectButton = HUDButton(title: "", target: nil, action: nil)
    private let muteButton = HUDButton(title: "", target: nil, action: nil)
    private let closeButton = HUDButton(title: "", target: nil, action: nil)
    private var hideWorkItem: DispatchWorkItem?
    var onReconnect: (() -> Void)?

    private var buttons: [HUDButton] {
        [minButton, maxButton, topButton, fullButton, reconnectButton, muteButton, closeButton]
    }

    override var isFlipped: Bool { true }

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
        layer?.backgroundColor = NSColor(calibratedRed: 0.03, green: 0.035, blue: 0.05, alpha: 0.82).cgColor

        titleLabel.textColor = .white
        titleLabel.font = .systemFont(ofSize: 12.5, weight: .semibold)
        titleLabel.lineBreakMode = .byTruncatingTail
        titleLabel.maximumNumberOfLines = 1
        infoLabel.textColor = NSColor(calibratedWhite: 0.78, alpha: 1)
        infoLabel.font = .monospacedSystemFont(ofSize: 11.5, weight: .regular)
        infoLabel.lineBreakMode = .byTruncatingTail
        infoLabel.maximumNumberOfLines = 1
        [titleLabel, infoLabel].forEach { addSubview($0) }

        buttons.forEach { button in
            button.bezelStyle = .rounded
            button.controlSize = .small
            button.imagePosition = .imageOnly
            button.imageScaling = .scaleProportionallyDown
            button.target = self
            addSubview(button)
        }
        minButton.action = #selector(onMin)
        maxButton.action = #selector(onMax)
        topButton.action = #selector(onTop)
        fullButton.action = #selector(onFull)
        reconnectButton.action = #selector(onReconnectTapped)
        muteButton.action = #selector(onMute)
        closeButton.action = #selector(onClose)
        refreshButtons()
    }

    required init?(coder: NSCoder) { fatalError() }

    override func setFrameSize(_ newSize: NSSize) {
        super.setFrameSize(newSize)
        needsLayout = true
    }

    private func applyIcon(_ button: HUDButton, symbol: String, title: String, active: Bool = false) {
        let configuration = NSImage.SymbolConfiguration(pointSize: 12, weight: .semibold)
        button.image = NSImage(systemSymbolName: symbol, accessibilityDescription: title)?
            .withSymbolConfiguration(configuration)
        button.title = ""
        button.toolTip = title
        button.setAccessibilityLabel(title)
        button.contentTintColor = active ? .controlAccentColor : nil
    }

    override func layout() {
        super.layout()
        let inset: CGFloat = 12
        let spacing: CGFloat = 6
        let available = max(0, bounds.width - inset * 2)
        let allButtons = buttons
        let widths = allButtons.map { _ in CGFloat(30) }

        func rowWidth(_ indices: [Int]) -> CGFloat {
            guard !indices.isEmpty else { return 0 }
            return indices.reduce(0) { $0 + widths[$1] } + spacing * CGFloat(indices.count - 1)
        }

        let allIndices = Array(0..<allButtons.count)
        let visibleIndices: [Int]
        if rowWidth(allIndices) <= available {
            visibleIndices = allIndices
        } else {
            var chosen: [Int] = []
            for index in [0, 1, 6, 5, 4, 2, 3] {
                let candidate = (chosen + [index]).sorted()
                if rowWidth(candidate) <= available { chosen = candidate }
            }
            visibleIndices = chosen.sorted()
        }

        for (index, button) in allButtons.enumerated() {
            button.isHidden = !visibleIndices.contains(index)
        }
        let rowTotal = rowWidth(visibleIndices)
        let buttonHeight = min(24, max(18, bounds.height - 14))
        var buttonX = bounds.width - inset - rowTotal
        for index in visibleIndices {
            let button = allButtons[index]
            button.frame = NSRect(x: buttonX, y: (bounds.height - buttonHeight) / 2, width: widths[index], height: buttonHeight)
            buttonX += widths[index] + spacing
        }

        let labelsStart = inset
        let labelsEnd = visibleIndices.isEmpty ? bounds.width - inset : (bounds.width - inset - rowTotal - spacing)
        let leftWidth = max(0, labelsEnd - labelsStart)
        let titleNatural = ceil(titleLabel.intrinsicContentSize.width)
        if leftWidth >= 150 {
            titleLabel.isHidden = false
            infoLabel.isHidden = false
            let titleWidth = min(titleNatural, max(60, leftWidth * 0.45))
            let infoWidth = max(0, leftWidth - titleWidth - spacing)
            titleLabel.frame = NSRect(x: labelsStart, y: (bounds.height - 17) / 2, width: titleWidth, height: 17)
            infoLabel.frame = NSRect(x: labelsStart + titleWidth + spacing, y: (bounds.height - 16) / 2, width: infoWidth, height: 16)
        } else if leftWidth >= 70 {
            titleLabel.isHidden = false
            infoLabel.isHidden = true
            titleLabel.frame = NSRect(x: labelsStart, y: (bounds.height - 17) / 2, width: leftWidth, height: 17)
        } else if leftWidth >= 40 {
            titleLabel.isHidden = true
            infoLabel.isHidden = false
            infoLabel.frame = NSRect(x: labelsStart, y: (bounds.height - 16) / 2, width: leftWidth, height: 16)
        } else {
            titleLabel.isHidden = true
            infoLabel.isHidden = true
        }
    }

    override func hitTest(_ point: NSPoint) -> NSView? {
        let hit = super.hitTest(point)
        if hit is NSButton { return hit }
        return nil
    }

    func setSource(_ name: String) {
        titleLabel.stringValue = name.isEmpty ? "GDW Mirror · NDI" : name
        needsLayout = true
    }

    func updateStats(fps: Double, width: Int, height: Int, audio: Bool, network: String) {
        let fpsText = String(format: "%.0f", fps)
        infoLabel.stringValue = "\(width)×\(height) · \(fpsText) fps" + (audio ? " · audio" : "") + " · \(network)"
        needsLayout = true
    }

    func refreshButtons() {
        let win = window as? ViewerWindow
        let alwaysOnTop = win?.alwaysOnTop ?? false
        let fullscreenMode = win?.fullscreenMode ?? false
        let maximized = win?.maximizedMode ?? false
        applyIcon(minButton, symbol: "minus", title: "Minimizar")
        applyIcon(maxButton,
                  symbol: maximized ? "arrow.down.right.and.arrow.up.left" : "arrow.up.left.and.arrow.down.right",
                  title: maximized ? "Restaurar tamaño" : "Maximizar")
        applyIcon(topButton,
                  symbol: alwaysOnTop ? "pin.fill" : "pin",
                  title: alwaysOnTop ? "Dejar de mantener siempre visible" : "Mantener siempre visible",
                  active: alwaysOnTop)
        applyIcon(fullButton,
                  symbol: fullscreenMode ? "rectangle.arrowtriangle.2.inward" : "rectangle.arrowtriangle.2.outward",
                  title: fullscreenMode ? "Salir de pantalla completa" : "Pantalla completa",
                  active: fullscreenMode)
        applyIcon(reconnectButton, symbol: "arrow.clockwise", title: "Reconectar a la fuente")
        applyIcon(muteButton,
                  symbol: viewerAudio.isMuted ? "speaker.slash.fill" : "speaker.wave.2.fill",
                  title: viewerAudio.isMuted ? "Activar audio" : "Silenciar audio",
                  active: viewerAudio.isMuted)
        applyIcon(closeButton, symbol: "xmark", title: "Cerrar")
        needsLayout = true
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
        needsLayout = true
        layoutSubtreeIfNeeded()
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

    @objc private func onReconnectTapped() {
        onReconnect?()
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

final class DonationBannerView: NSView {
    var onDonate: (() -> Void)?

    private let iconView = NSImageView()
    private let titleLabel = NSTextField(labelWithString: "GDW Mirror es gratis")
    private let subtitleLabel = NSTextField(labelWithString: "Si te sirve, puedes apoyar el desarrollo")
    private let supportButton = HUDButton(title: "Apoyar", target: nil, action: nil)

    private let cardBackground = NSColor(calibratedRed: 0.075, green: 0.102, blue: 0.173, alpha: 1.0)
    private let cardBorder = NSColor(calibratedRed: 0.208, green: 0.314, blue: 0.510, alpha: 1.0)
    private let accentColor = NSColor(calibratedRed: 0.345, green: 0.639, blue: 1.0, alpha: 1.0)
    private let darkTextColor = NSColor(calibratedRed: 0.043, green: 0.047, blue: 0.067, alpha: 1.0)

    override var isFlipped: Bool { true }

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        setup()
    }

    required init?(coder: NSCoder) { fatalError() }

    private func setup() {
        wantsLayer = true
        layer?.backgroundColor = cardBackground.cgColor
        layer?.borderColor = cardBorder.cgColor
        layer?.borderWidth = 1
        layer?.cornerRadius = 14
        layer?.masksToBounds = true

        iconView.image = NSImage(systemSymbolName: "gift", accessibilityDescription: nil)?
            .withSymbolConfiguration(NSImage.SymbolConfiguration(pointSize: 20, weight: .semibold))
        iconView.imageScaling = .scaleProportionallyUpOrDown
        iconView.contentTintColor = accentColor

        titleLabel.font = .systemFont(ofSize: 13.5, weight: .semibold)
        titleLabel.textColor = .white
        titleLabel.lineBreakMode = .byTruncatingTail
        titleLabel.maximumNumberOfLines = 1
        subtitleLabel.font = .systemFont(ofSize: 11.5, weight: .medium)
        subtitleLabel.textColor = NSColor(calibratedWhite: 0.72, alpha: 1.0)
        subtitleLabel.lineBreakMode = .byTruncatingTail
        subtitleLabel.maximumNumberOfLines = 1

        supportButton.isBordered = false
        supportButton.wantsLayer = true
        supportButton.layer?.backgroundColor = accentColor.cgColor
        supportButton.layer?.cornerRadius = 14
        supportButton.layer?.masksToBounds = true
        supportButton.focusRingType = .none
        supportButton.attributedTitle = NSAttributedString(
            string: "Apoyar",
            attributes: [
                .foregroundColor: darkTextColor,
                .font: NSFont.systemFont(ofSize: 12.5, weight: .semibold),
            ]
        )
        supportButton.target = self
        supportButton.action = #selector(onSupport)

        [iconView, titleLabel, subtitleLabel, supportButton].forEach { addSubview($0) }
    }

    override func setFrameSize(_ newSize: NSSize) {
        super.setFrameSize(newSize)
        needsLayout = true
    }

    override func layout() {
        super.layout()
        let buttonWidth: CGFloat = 86
        let buttonHeight: CGFloat = 30
        let buttonFrame = NSRect(x: bounds.width - buttonWidth - 16, y: 21, width: buttonWidth, height: buttonHeight)
        supportButton.frame = buttonFrame
        iconView.frame = NSRect(x: 16, y: 23, width: 26, height: 26)
        let textX: CGFloat = 52
        let textWidth = max(0, buttonFrame.minX - textX - 8)
        titleLabel.frame = NSRect(x: textX, y: 13, width: textWidth, height: 17)
        subtitleLabel.frame = NSRect(x: textX, y: 32, width: textWidth, height: 16)
    }

    override func hitTest(_ point: NSPoint) -> NSView? {
        guard let hit = super.hitTest(point) else { return nil }
        if hit === supportButton || hit.isDescendant(of: supportButton) {
            return supportButton
        }
        return nil
    }

    @objc private func onSupport() {
        onDonate?()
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
    private var donationBanner: DonationBannerView?
    private var donationTimer: Timer?
    private var donationHideWorkItem: DispatchWorkItem?
    private var donationShownAt: Date?
    private var donationBobOffset: CGFloat = 0
    private static let donationDuration: TimeInterval = 8.0

    func setVideoImage(_ image: CGImage) {
        lastImage = image
        layer?.contents = image
    }

    func showEnded() {
        guard !endedShown else { return }
        endedShown = true
        hideDonationBanner(animated: false)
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

    func hideEnded() {
        guard endedShown else { return }
        endedView?.removeFromSuperview()
        endedView = nil
        endedShown = false
        if let lastImage {
            layer?.contents = lastImage
        } else {
            layer?.contents = nil
        }
    }

    func showDonationBanner() {
        guard donationBanner == nil else { return }
        let banner = DonationBannerView(frame: .zero)
        banner.onDonate = { emit(["type": "donate"]) }
        addSubview(banner)
        donationBanner = banner
        donationShownAt = Date()
        donationBobOffset = 0
        layoutDonationBanner()
        let timer = Timer(timeInterval: 1.0 / 30.0, repeats: true) { [weak self] _ in
            guard let self, let started = self.donationShownAt else { return }
            let elapsedMs = Date().timeIntervalSince(started) * 1000.0
            self.donationBobOffset = CGFloat(2.0 * sin(elapsedMs / 220.0))
            self.layoutDonationBanner()
        }
        RunLoop.main.add(timer, forMode: .common)
        donationTimer = timer
        let hideItem = DispatchWorkItem { [weak self] in
            self?.hideDonationBanner(animated: true)
        }
        donationHideWorkItem = hideItem
        DispatchQueue.main.asyncAfter(deadline: .now() + Self.donationDuration, execute: hideItem)
    }

    func hideDonationBanner(animated: Bool) {
        donationTimer?.invalidate()
        donationTimer = nil
        donationHideWorkItem?.cancel()
        donationHideWorkItem = nil
        donationShownAt = nil
        donationBobOffset = 0
        guard let banner = donationBanner else { return }
        donationBanner = nil
        if animated {
            NSAnimationContext.runAnimationGroup({ context in
                context.duration = 0.35
                banner.animator().alphaValue = 0
            }, completionHandler: {
                banner.removeFromSuperview()
            })
        } else {
            banner.removeFromSuperview()
        }
    }

    private func layoutDonationBanner() {
        guard let banner = donationBanner else { return }
        let width = min(460, bounds.width - 24)
        let height: CGFloat = 72
        guard width >= 260, bounds.height >= height + 16 else {
            banner.isHidden = true
            return
        }
        banner.isHidden = false
        let x = (bounds.width - width) / 2
        let y = bounds.height - height - 20 + donationBobOffset
        let frame = NSRect(x: x, y: y, width: width, height: height)
        if banner.frame != frame {
            banner.frame = frame
            banner.needsLayout = true
            banner.layoutSubtreeIfNeeded()
        }
    }

    override func setFrameSize(_ newSize: NSSize) {
        super.setFrameSize(newSize)
        layoutDonationBanner()
        if let overlay {
            overlay.frame = NSRect(x: 0, y: 0, width: bounds.width, height: 40)
        }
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
        let minWidth: CGFloat = 320
        let minHeight: CGFloat = 180
        let hasHorizontal = info.left || info.right
        let hasVertical = info.top || info.bottom
        var width = info.startFrame.width
        var height = info.startFrame.height

        if hasHorizontal && (!hasVertical || abs(dx) >= abs(dy)) {
            width = info.right ? info.startFrame.width + dx : info.startFrame.width - dx
            width = max(minWidth, width)
            height = width / aspect
            if height < minHeight {
                height = minHeight
                width = height * aspect
            }
        } else if hasVertical {
            height = info.bottom ? info.startFrame.height - dy : info.startFrame.height + dy
            height = max(minHeight, height)
            width = height * aspect
            if width < minWidth {
                width = minWidth
                height = width / aspect
            }
        } else {
            width = max(minWidth, info.startFrame.width)
            height = width / aspect
        }

        var originX = info.startFrame.minX
        var originY = info.startFrame.minY
        if info.left {
            originX = info.startFrame.maxX - width
        } else if info.right || !hasHorizontal {
            originX = info.startFrame.minX
        }
        if info.top {
            originY = info.startFrame.minY
        } else if info.bottom || !hasVertical {
            originY = info.startFrame.maxY - height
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
    var videoAspectRatio: CGFloat = 16.0 / 9.0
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

    private static func aspectFitFrame(in bounds: NSRect, aspect: CGFloat) -> NSRect {
        let ratio = aspect > 0.01 ? aspect : 16.0 / 9.0
        var width = bounds.width
        var height = width / ratio
        if height > bounds.height {
            height = bounds.height
            width = height * ratio
        }
        return NSRect(x: bounds.midX - width / 2, y: bounds.midY - height / 2, width: width, height: height)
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
                setFrame(Self.aspectFitFrame(in: screen.visibleFrame, aspect: videoAspectRatio), display: true)
            }
        }
    }

    /// Ajusta la ventana para que su proporción coincida con la del video, sin dejar bordes negros.
    func fitWindowToVideoAspect() {
        guard !fullscreenMode else { return }
        let ratio = videoAspectRatio > 0.01 ? videoAspectRatio : 16.0 / 9.0
        if maximizedMode, let screen = screen ?? NSScreen.main {
            setFrame(Self.aspectFitFrame(in: screen.visibleFrame, aspect: ratio), display: true)
            return
        }
        let current = frame
        let visible = (screen ?? NSScreen.main)?.visibleFrame
        var height = current.height
        var width = height * ratio
        if let visible, width > visible.width {
            width = visible.width
            height = width / ratio
        }
        var originX = current.midX - width / 2
        var originY = current.midY - height / 2
        if let visible {
            originX = min(max(originX, visible.minX), visible.maxX - width)
            originY = min(max(originY, visible.minY), visible.maxY - height)
        }
        setFrame(NSRect(x: originX, y: originY, width: width, height: height), display: true)
    }

    @objc func toggleFullscreenAction() { toggleFullscreenMode() }
    @objc func toggleAlwaysOnTopAction() { toggleAlwaysOnTop() }
    @objc func toggleMuteAction() { viewerAudio.toggleMute() }
    @objc func minimizeAction() { minimizeWindow() }
    @objc func maximizeAction() { toggleMaximizeMode() }
    @objc func closeAction() { NSApplication.shared.terminate(nil) }
}

func viewerApplicationIcon() -> NSImage? {
    let execURL = (Bundle.main.executableURL ?? URL(fileURLWithPath: CommandLine.arguments[0])).resolvingSymlinksInPath()
    var candidates: [URL] = []
    var url = execURL
    while url.path != "/" && !url.path.isEmpty {
        if url.pathExtension.lowercased() == "app" {
            if let appBundle = Bundle(url: url) {
                let iconFile = (appBundle.object(forInfoDictionaryKey: "CFBundleIconFile") as? String) ?? "icon.icns"
                let name = iconFile.hasSuffix(".icns") ? iconFile : "\(iconFile).icns"
                if let resources = appBundle.resourceURL {
                    candidates.append(resources.appendingPathComponent(name))
                    candidates.append(resources.appendingPathComponent("icon.icns"))
                }
            }
            candidates.append(url.appendingPathComponent("Contents/Resources/icon.icns"))
            break
        }
        let parent = url.deletingLastPathComponent()
        if parent.path == url.path { break }
        url = parent
    }
    // El visor se ejecuta como binario auxiliar dentro de Resources; busca el
    // icono de la app contenedora subiendo desde el ejecutable.
    var dir = execURL.deletingLastPathComponent()
    for _ in 0..<10 {
        candidates.append(dir.appendingPathComponent("icon.icns"))
        candidates.append(dir.appendingPathComponent("Resources/icon.icns"))
        if dir.path == "/" || dir.path.isEmpty { break }
        let parent = dir.deletingLastPathComponent()
        if parent.path == dir.path { break }
        dir = parent
    }
    for candidate in candidates {
        if let image = NSImage(contentsOf: candidate), !image.representations.isEmpty {
            return image
        }
    }
    url = execURL
    while url.path != "/" && !url.path.isEmpty {
        if url.pathExtension.lowercased() == "app" {
            let icon = NSWorkspace.shared.icon(forFile: url.path)
            if !icon.representations.isEmpty { return icon }
            break
        }
        let parent = url.deletingLastPathComponent()
        if parent.path == url.path { break }
        url = parent
    }
    return nil
}

func installViewerMainMenu() {
    let mainMenu = NSMenu()
    let appMenuItem = NSMenuItem(title: "GDW Mirror", action: nil, keyEquivalent: "")
    let appMenu = NSMenu(title: "GDW Mirror")
    appMenu.addItem(withTitle: "Cerrar visor", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
    appMenuItem.submenu = appMenu
    mainMenu.addItem(appMenuItem)
    NSApp.mainMenu = mainMenu
}

final class ViewerDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate {
    var window: NSWindow?
    var focusSignalSource: DispatchSourceSignal?
    var viewerIcon: NSImage?

    func applyViewerIcon() {
        guard let viewerIcon else { return }
        NSApp.applicationIconImage = viewerIcon
        NSApp.dockTile.display()
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    func applicationDidFinishLaunching(_ notification: Notification) {
        applyViewerIcon()
    }

    func windowWillClose(_ notification: Notification) { NSApplication.shared.terminate(nil) }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        bringViewerToFront()
        return true
    }

    func applicationDidBecomeActive(_ notification: Notification) {
        applyViewerIcon()
        guard let window, !window.isMiniaturized, window.isVisible else { return }
        window.orderFront(nil)
    }

    func bringViewerToFront() {
        guard let window else { return }
        if window.isMiniaturized {
            window.deminiaturize(nil)
        }
        NSApp.unhide(nil)
        window.makeKeyAndOrderFront(nil)
        window.orderFrontRegardless()
        NSApp.activate(ignoringOtherApps: true)
        if let contentView = window.contentView {
            window.makeFirstResponder(contentView)
        }
    }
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

    func resetPlayback() {
        DispatchQueue.main.async { [weak self] in
            self?.player?.stop()
        }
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
    let allowDonationBanner = !CommandLine.arguments.contains("--no-donation-banner")
    guard !name.isEmpty || !url.isEmpty else { emitError("Falta --name o --url") }
    guard cndi_initialize() != 0 else { emitError("No se pudo inicializar NDI") }
    let app = NSApplication.shared
    app.setActivationPolicy(.regular)
    let delegate = ViewerDelegate()
    let viewerIcon = viewerApplicationIcon()
    delegate.viewerIcon = viewerIcon
    if let viewerIcon {
        app.applicationIconImage = viewerIcon
        app.dockTile.display()
    }
    installViewerMainMenu()
    app.delegate = delegate

    let window = ViewerWindow(contentRect: NSRect(x: 0, y: 0, width: 960, height: 540),
                              styleMask: [.borderless, .miniaturizable],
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
    let overlay = ViewerOverlay(frame: NSRect(x: 0, y: 0, width: view.bounds.width, height: 40))
    overlay.autoresizingMask = [.width]
    overlay.setSource(name)
    overlay.isHidden = true
    let reconnectRequest = ViewerReconnectRequest()
    overlay.onReconnect = { [weak overlay, weak view] in
        reconnectRequest.request()
        emit(["type": "status", "state": "reconnecting"])
        DispatchQueue.main.async {
            view?.hideEnded()
            view?.showReconnectNotice()
            overlay?.showForAWhile()
        }
    }
    view.addSubview(overlay)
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
    let focusSource = DispatchSource.makeSignalSource(signal: SIGUSR1, queue: .main)
    focusSource.setEventHandler { [weak delegate] in
        delegate?.bringViewerToFront()
    }
    focusSource.resume()
    delegate.focusSignalSource = focusSource
    delegate.applyViewerIcon()
    app.activate(ignoringOtherApps: true)

    let receiveQueue = DispatchQueue(label: "mx.gdw.ndi.receive", qos: .userInteractive)
    var gotFirstFrame = false
    var donationShown = !allowDonationBanner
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
        var missing = false
        var missingSince: Date?
        var ended = false
        var retryDelay: TimeInterval = 1.0
        func waitBeforeRetry() {
            let deadline = Date().addingTimeInterval(retryDelay)
            while Date() < deadline {
                if reconnectRequest.isRequested() { return }
                usleep(100_000)
            }
            retryDelay = min(retryDelay * 2, 15.0)
        }
        while true {
            if reconnectRequest.consume() {
                retryDelay = 1.0
                missing = false
                missingSince = nil
                ended = false
                currentURL = url.isEmpty ? nil : url
                audioSeen = false
                viewerAudio.resetPlayback()
                DispatchQueue.main.async {
                    view.hideEnded()
                    view.showReconnectNotice()
                    overlay.showForAWhile()
                }
                emit(["type": "status", "state": "reconnecting"])
            }
            if let finder {
                let found = ndiSourceExists(finder, name: name)
                if found {
                    if missing && ended {
                        ended = false
                        DispatchQueue.main.async {
                            view.hideEnded()
                            view.showReconnectNotice()
                        }
                        emit(["type": "status", "state": "reconnecting"])
                    }
                    missing = false
                    missingSince = nil
                } else {
                    if !missing {
                        missing = true
                        missingSince = Date()
                    }
                    if let started = missingSince, Date().timeIntervalSince(started) > 5.0, !ended {
                        ended = true
                        emit(["type": "status", "state": "ended"])
                        DispatchQueue.main.async { view.showEnded() }
                    }
                    waitBeforeRetry()
                    continue
                }
            }
            guard let recv = cndi_recv_open(name.isEmpty ? nil : name, currentURL) else {
                DispatchQueue.main.async { view.showReconnectNotice() }
                emit(["type": "status", "state": "reconnecting"])
                waitBeforeRetry()
                currentURL = nil
                continue
            }
            var lastVideoDate = Date()
            var lastSourceCheck = Date()
            var gotVideoThisConnection = false
            var endedThisConnection = false
            inner: while true {
                if reconnectRequest.isRequested() { break inner }
                let result = cndi_recv_capture_full(recv, &info, &audioInfo, 200)
                if result < 0 { break inner }
                if Date().timeIntervalSince(lastVideoDate) > 15.0 { break inner }
                if let finder, Date().timeIntervalSince(lastSourceCheck) >= 1.0 {
                    lastSourceCheck = Date()
                    if !ndiSourceExists(finder, name: name) {
                        if !missing {
                            missing = true
                            missingSince = Date()
                        } else if let started = missingSince, Date().timeIntervalSince(started) > 5.0, !ended {
                            ended = true
                            emit(["type": "status", "state": "ended"])
                            DispatchQueue.main.async { view.showEnded() }
                            endedThisConnection = true
                            break inner
                        }
                    } else {
                        missing = false
                        missingSince = nil
                    }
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
                    retryDelay = 1.0
                    missing = false
                    missingSince = nil
                    ended = false
                    DispatchQueue.main.async {
                        view.hideEnded()
                        view.hideReconnectNotice()
                    }
                    emit(["type": "status", "state": "connected"])
                }
                let xres = Int(info.xres)
                let yres = Int(info.yres)
                let stride = Int(info.line_stride_in_bytes)
                guard xres > 0, yres > 0, stride > 0 else { continue }
                let data = Data(bytes: info.data, count: stride * yres)
                guard let image = makeCGImage(data: data, xres: xres, yres: yres, stride: stride) else { continue }
                DispatchQueue.main.async {
                    let aspect = CGFloat(xres) / CGFloat(yres)
                    view.videoAspectRatio = aspect
                    view.setVideoImage(image)
                    if !gotFirstFrame {
                        gotFirstFrame = true
                        window.videoAspectRatio = aspect
                        if let screen = window.screen ?? NSScreen.main {
                            let visible = screen.visibleFrame
                            let maxW = visible.width * 0.85
                            let maxH = visible.height * 0.85
                            let scale = min(1.0, min(maxW / CGFloat(xres), maxH / CGFloat(yres)))
                            let size = NSSize(width: CGFloat(xres) * scale, height: CGFloat(yres) * scale)
                            window.setContentSize(size)
                            window.center()
                        }
                        if !donationShown {
                            donationShown = true
                            view.showDonationBanner()
                        }
                        emit(["type": "started", "name": name, "width": xres, "height": yres])
                    } else if abs(window.videoAspectRatio - aspect) > 0.002 {
                        window.videoAspectRatio = aspect
                        window.fitWindowToVideoAspect()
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
            if reconnectRequest.isRequested() { continue }
            if endedThisConnection { continue }
            DispatchQueue.main.async { view.showReconnectNotice() }
            emit(["type": "status", "state": "reconnecting"])
            currentURL = nil
            waitBeforeRetry()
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
