/*
 * LevelSensor.qml -- reads the accelerometer for the level (roll and tilt).
 * Loaded through a Loader by rawfish-ir.qml so that a device without the QtSensors
 * QML module still runs the app (the level is then simply unavailable).
 *
 * Gravity in the device frame (Qt: x right, y up, z out of the screen; at rest
 * the accelerometer reads the reaction to gravity, i.e. "up"):
 *   roll  = -atan2(x, y)     0 when the phone stands upright, in degrees
 *                            (sign checked on the device: the first,
 *                            unsigned version turned the line the wrong way)
 *   pitch = atan2(z, sqrt(x² + y²))
 *                            0 when the phone is vertical, positive when the
 *                            screen faces up (the back camera points down)
 * A low-pass filter and a small dead band steady the readings.
 *
 * gx, gy, gz: the same reading as a unit vector ("up" in the device frame),
 * through the same low-pass filter. Roll and pitch lose their meaning when
 * the lens points straight up or down; the vector does not, and the level
 * uses it to mark the points straight above and below (rawfish-ir.qml).
 */
import QtQuick 2.6
import QtSensors 5.0

Item {
    id: level
    property bool active: false
    property real roll: 0          // degrees
    property real pitch: 0         // degrees
    property bool valid: false
    property int readings: 0       // readings received since activation (diagnostics)
    property real fRoll: 0         // the filtered readings (roll / pitch show them
    property real fPitch: 0        // through the dead band)
    property real gx: 0            // "up" as a filtered unit vector, device frame
    property real gy: 1
    property real gz: 0

    Accelerometer {
        id: acc
        active: level.active
        dataRate: 25
        onReadingChanged: {
            var x = reading.x, y = reading.y, z = reading.z
            // Sign measured on the JP2: atan2(x, y) turned the line the wrong way.
            var r = -Math.atan2(x, y) * 180 / Math.PI
            var p = Math.atan2(z, Math.sqrt(x * x + y * y)) * 180 / Math.PI
            // Low-pass (0.12 of the new reading at 25 Hz: about a third of a
            // second to follow the hand, steady against the sensor's noise --
            // 0.25 trembled on the JP2), then a dead band of 0.05 degrees on
            // what is shown, so the residual noise moves neither the cross nor
            // the degrees (ui 176). Roll wraps at +-180.
            var dr = r - level.fRoll
            if (dr > 180) dr -= 360
            if (dr < -180) dr += 360
            // 0.08 and a 0.15 degree dead band (ui 197): the busier sessions of
            // 0.2 deliver the readings less evenly, and 0.12 / 0.05 trembled again.
            level.fRoll = level.valid ? level.fRoll + 0.08 * dr : r
            level.fPitch = level.valid ? level.fPitch + 0.08 * (p - level.fPitch) : p
            if (!level.valid || Math.abs(level.fRoll - level.roll) > 0.15) level.roll = level.fRoll
            if (!level.valid || Math.abs(level.fPitch - level.pitch) > 0.15) level.pitch = level.fPitch
            // The vector: normalised, then the same 0.08 low-pass (no dead
            // band: the marks it places move smoothly, and they only matter
            // near the centre, where the filter alone holds them still).
            var n = Math.sqrt(x * x + y * y + z * z)
            if (n > 0) {
                x /= n; y /= n; z /= n
                var k = level.valid ? 0.08 : 1
                var vx = level.gx + k * (x - level.gx)
                var vy = level.gy + k * (y - level.gy)
                var vz = level.gz + k * (z - level.gz)
                var m = Math.sqrt(vx * vx + vy * vy + vz * vz)
                if (m > 0) { level.gx = vx / m; level.gy = vy / m; level.gz = vz / m }
            }
            level.valid = true
            level.readings += 1
        }
    }
    onActiveChanged: { if (!active) valid = false; readings = 0 }
}
