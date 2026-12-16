import AppKit
import SwiftUI

@main
struct GDWMirrorApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate

    var body: some Scene {
        MenuBarExtra("GDW Mirror", systemImage: "rectangle.on.rectangle") {
            MirrorMenuView(model: appDelegate.model)
        }
        .menuBarExtraStyle(.window)
    }
}

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    let model = MirrorModel()

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.accessory)
        model.start()
    }

    func applicationWillTerminate(_ notification: Notification) {
        model.shutdown()
    }
}

private enum MenuPanel {
    case main, about, tools
}

private extension Color {
    static let panelBackground = Color(red: 0.043, green: 0.047, blue: 0.067)
    static let cardBackground = Color(red: 0.067, green: 0.078, blue: 0.11)
    static let cardBorder = Color(red: 0.137, green: 0.153, blue: 0.2)
    static let mutedText = Color(red: 0.55, green: 0.59, blue: 0.66)
    static let accentBlue = Color(red: 0.145, green: 0.388, blue: 0.922)
    static let dangerRed = Color(red: 0.725, green: 0.11, blue: 0.11)
}

private struct Card<Content: View>: View {
    let content: Content
    init(@ViewBuilder content: () -> Content) { self.content = content() }
    var body: some View {
        content
            .padding(10)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(Color.cardBackground)
            .overlay(RoundedRectangle(cornerRadius: 10).stroke(Color.cardBorder, lineWidth: 1))
            .cornerRadius(10)
    }
}

private struct FullWidthButtonStyle: ButtonStyle {
    var background: Color = Color(red: 0.09, green: 0.105, blue: 0.145)
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.system(size: 12))
            .foregroundStyle(Color(red: 0.95, green: 0.96, blue: 0.98))
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 10)
            .padding(.vertical, 8)
            .background(background.opacity(configuration.isPressed ? 0.75 : 1))
            .overlay(RoundedRectangle(cornerRadius: 7).stroke(Color.cardBorder, lineWidth: 1))
            .cornerRadius(7)
    }
}

private struct IconButtonStyle: ButtonStyle {
    var size: CGFloat = 26
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.system(size: size >= 32 ? 16 : 13))
            .foregroundStyle(Color.mutedText)
            .frame(width: size, height: size)
            .background(Color(red: 0.09, green: 0.105, blue: 0.145).opacity(configuration.isPressed ? 1 : (size >= 32 ? 1 : 0)))
            .overlay(RoundedRectangle(cornerRadius: 7).stroke(size >= 32 ? Color.cardBorder : Color.clear, lineWidth: 1))
            .cornerRadius(7)
    }
}

struct MirrorMenuView: View {
    @ObservedObject var model: MirrorModel
    @State private var panel: MenuPanel = .main

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            header
            switch panel {
            case .main: mainPanel
            case .about: aboutPanel
            case .tools: toolsPanel
            }
        }
        .padding(14)
        .frame(width: 370, alignment: .leading)
        .background(Color.panelBackground)
        .preferredColorScheme(.dark)
    }

    private var header: some View {
        HStack(alignment: .top, spacing: 4) {
            VStack(alignment: .leading, spacing: 2) {
                Text(model.hostName).font(.system(size: 15, weight: .semibold)).foregroundStyle(.white)
                Text("NDI® · \(model.sharing ? "compartiendo" : "red local")")
                    .font(.system(size: 11)).foregroundStyle(Color.mutedText)
            }
            Spacer()
            Button { panel = panel == .about ? .main : .about } label: { Image(systemName: "info.circle") }
                .buttonStyle(IconButtonStyle()).help("Acerca de")
            Button { panel = panel == .tools ? .main : .tools } label: { Image(systemName: "wrench.and.screwdriver") }
                .buttonStyle(IconButtonStyle()).help("Herramientas")
            Button { model.openURL("https://www.paypal.com/paypalme/gestiondigitalweb") } label: { Image(systemName: "heart") }
                .buttonStyle(IconButtonStyle()).help("Donaciones")
        }
    }

    private var mainPanel: some View {
        VStack(alignment: .leading, spacing: 10) {
            Card {
                VStack(alignment: .leading, spacing: 8) {
                    HStack(spacing: 8) {
                        Button(model.sharing ? "Detener compartición" : (model.starting ? "Iniciando…" : "Compartir pantalla")) {
                            model.toggleShare()
                        }
                        .buttonStyle(.borderedProminent)
                        .tint(model.sharing ? Color.dangerRed : Color.accentBlue)
                        .disabled(model.starting)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        Button { model.refreshDisplays() } label: { Image(systemName: "arrow.clockwise") }
                            .buttonStyle(IconButtonStyle(size: 34)).help("Actualizar pantallas")
                    }
                    Text("PANTALLA A COMPARTIR").font(.system(size: 10, weight: .semibold)).foregroundStyle(Color.mutedText)
                    Picker("Pantalla", selection: Binding(get: { model.selectedDisplayID }, set: { model.setDisplay($0) })) {
                        ForEach(model.displays) { display in
                            Text("\(display.name) · \(display.width)×\(display.height)").tag(Optional(display.id))
                        }
                    }
                    .labelsHidden()
                    .disabled(model.sharing || model.starting || model.displays.isEmpty)
                    HStack(spacing: 8) {
                        VStack(alignment: .leading, spacing: 4) {
                            Text("RESOLUCIÓN ENVIADA").font(.system(size: 10, weight: .semibold)).foregroundStyle(Color.mutedText)
                            Picker("Resolución", selection: Binding(get: { model.scaleMode }, set: { model.setScaleMode($0) })) {
                                ForEach(model.scaleOptions) { option in Text(option.label).tag(option.id) }
                            }.labelsHidden().disabled(model.starting)
                        }
                        VStack(alignment: .leading, spacing: 4) {
                            Text("FPS").font(.system(size: 10, weight: .semibold)).foregroundStyle(Color.mutedText)
                            Picker("FPS", selection: Binding(get: { model.fps }, set: { model.setFps($0) })) {
                                ForEach(model.fpsOptions, id: \.self) { value in Text("\(value) fps").tag(value) }
                            }.labelsHidden().frame(width: 92).disabled(model.starting)
                        }
                    }
                    Toggle("Incluir audio del sistema", isOn: Binding(get: { model.audio }, set: { model.setAudio($0) }))
                        .toggleStyle(.checkbox)
                        .font(.system(size: 12))
                        .disabled(model.starting)
                    Text(model.error ?? model.status)
                        .font(.system(size: 12))
                        .foregroundStyle(model.error != nil ? Color.red : (model.sharing ? Color.green : Color.mutedText))
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            Card {
                VStack(alignment: .leading, spacing: 8) {
                    HStack {
                        Text("FUENTES NDI EN LA RED").font(.system(size: 10, weight: .semibold)).foregroundStyle(Color.mutedText)
                        Spacer()
                        Button { model.refreshSources() } label: { Image(systemName: "arrow.clockwise") }
                            .buttonStyle(IconButtonStyle(size: 34)).help("Buscar fuentes NDI")
                    }
                    if model.sources.isEmpty {
                        Text("Buscando fuentes NDI remotas…").font(.system(size: 11)).foregroundStyle(Color.mutedText)
                    } else {
                        ScrollView {
                            VStack(spacing: 6) {
                                ForEach(model.sources) { source in
                                    HStack(spacing: 8) {
                                        Text(source.name).font(.system(size: 12)).lineLimit(1).truncationMode(.middle)
                                        Spacer()
                                        Button(model.viewing == source.name ? "Viendo" : "Ver") { model.view(source: source) }
                                            .buttonStyle(.bordered)
                                            .controlSize(.small)
                                            .disabled(model.sharing)
                                    }
                                    .padding(.horizontal, 7).padding(.vertical, 6)
                                    .background(Color(red: 0.05, green: 0.06, blue: 0.09))
                                    .overlay(RoundedRectangle(cornerRadius: 7).stroke(Color(red: 0.118, green: 0.137, blue: 0.188), lineWidth: 1))
                                    .cornerRadius(7)
                                }
                            }
                        }
                        .frame(maxHeight: 150)
                    }
                }
            }
            Button("Salir de GDW Mirror") { model.quit() }
                .buttonStyle(FullWidthButtonStyle(background: Color(red: 0.09, green: 0.105, blue: 0.145)))
                .frame(maxWidth: .infinity)
        }
    }

    private var aboutPanel: some View {
        VStack(alignment: .leading, spacing: 10) {
            Card {
                VStack(alignment: .leading, spacing: 8) {
                    Text("Acerca de GDW Mirror v2.0.0").font(.system(size: 14, weight: .semibold))
                    Text("Versión 2.0.0 basada en NDI®: reemplaza el transporte WebRTC por NDI de alta calidad y captura nativa por plataforma.")
                        .font(.system(size: 12)).foregroundStyle(Color(red: 0.72, green: 0.76, blue: 0.82))
                    VStack(alignment: .leading, spacing: 4) {
                        ForEach([
                            "Vídeo y audio del sistema opcional viajando en la misma fuente NDI.",
                            "Resolución nativa HiDPI, renderizada 1x, media o 1080p; 30/60/90 fps.",
                            "Visor flotante sin bordes con HUD autoocultable (resolución, FPS, audio y controles).",
                            "Pantalla completa, siempre visible, minimizar/maximizar y silencio de audio.",
                            "Reconexión automática y estado explícito cuando la transmisión termina.",
                            "Solo detecta fuentes NDI remotas activas; sin instalar NDI aparte.",
                            "macOS y Windows con helper nativo (ScreenCaptureKit / DXGI + WASAPI).",
                        ], id: \.self) { item in
                            Text("• \(item)").font(.system(size: 11.5)).foregroundStyle(Color(red: 0.72, green: 0.76, blue: 0.82))
                                .fixedSize(horizontal: false, vertical: true)
                        }
                    }
                }
            }
            Card {
                VStack(alignment: .leading, spacing: 8) {
                    Text("Tecnología NDI®").font(.system(size: 14, weight: .semibold))
                    (Text("NDI® es una marca registrada de Vizrt NDI AB. GDW Mirror utiliza el NDI SDK bajo licencia royalty-free; ") +
                     Text("más información en ndi.video").underline().foregroundStyle(Color(red: 0.38, green: 0.65, blue: 0.98)) +
                     Text(". La librería NDI va incluida en la aplicación."))
                        .font(.system(size: 12))
                        .foregroundStyle(Color(red: 0.72, green: 0.76, blue: 0.82))
                        .onTapGesture { model.openURL("https://ndi.video/") }
                }
            }
            Card {
                VStack(alignment: .leading, spacing: 8) {
                    Text("Enlaces").font(.system(size: 14, weight: .semibold))
                    Button("Sitio del proyecto · mirror.gdw.mx") { model.openURL("https://mirror.gdw.mx/") }.buttonStyle(FullWidthButtonStyle())
                    Button("Más sobre NDI® · ndi.video") { model.openURL("https://ndi.video/") }.buttonStyle(FullWidthButtonStyle())
                    Button("Autor · José Cruz Chávez") { model.openURL("https://josecruzchavez.com") }.buttonStyle(FullWidthButtonStyle())
                    Button("Invítame un café · Donaciones") { model.openURL("https://www.paypal.com/paypalme/gestiondigitalweb") }.buttonStyle(FullWidthButtonStyle())
                }
            }
            Button("← Volver") { panel = .main }
                .buttonStyle(.bordered)
                .controlSize(.small)
        }
    }

    private var toolsPanel: some View {
        VStack(alignment: .leading, spacing: 10) {
            Card {
                VStack(alignment: .leading, spacing: 8) {
                    Text("Herramientas").font(.system(size: 14, weight: .semibold))
                    Button("Copiar diagnóstico") { model.copyDiagnostics() }.buttonStyle(FullWidthButtonStyle())
                    Button("Consultar nuevas versiones en GitHub") { model.openURL("https://github.com/josecruzchavez/gdw-mirror/releases") }.buttonStyle(FullWidthButtonStyle())
                    Button("Abrir carpeta de diagnóstico") { model.openDiagnosticsFolder() }.buttonStyle(FullWidthButtonStyle())
                    Button("Abrir permisos de grabación de pantalla") { model.openPermissions() }.buttonStyle(FullWidthButtonStyle())
                }
            }
            Button("← Volver") { panel = .main }
                .buttonStyle(.bordered)
                .controlSize(.small)
        }
    }
}
