import Foundation
import CoreImage
import CoreGraphics
// Private input over stdin; nothing is uploaded or sent to an external QR service.
let b = FileHandle.standardInput.readDataToEndOfFile()
guard CommandLine.arguments.count == 2, !b.isEmpty, b.count <= 300,
      let f = CIFilter(name: "CIQRCodeGenerator") else { exit(1) }
f.setValue(b, forKey: "inputMessage")
f.setValue("M", forKey: "inputCorrectionLevel")
guard let qr = f.outputImage, let color = CGColorSpace(name: CGColorSpace.sRGB) else { exit(1) }
let extent = qr.extent.insetBy(dx: -5, dy: -5)
let white = CIImage(color: CIColor(red: 1, green: 1, blue: 1)).cropped(to: extent)
let padded = qr.composited(over: white).cropped(to: extent)
let image = padded.transformed(by: CGAffineTransform(scaleX: 12, y: 12))
let context = CIContext(options: [.useSoftwareRenderer: true])
let destination = URL(fileURLWithPath: CommandLine.arguments[1])
try context.writePNGRepresentation(of: image, to: destination, format: .RGBA8, colorSpace: color)
