#include "ArduinoController.h"

#include <QSerialPortInfo>

ArduinoController::ArduinoController(QObject* parent)
    : QObject(parent)
{
    connect(&m_port, &QSerialPort::readyRead, this, &ArduinoController::onReadyRead);
    connect(&m_port, &QSerialPort::errorOccurred, this, [this](QSerialPort::SerialPortError e) {
        if (e == QSerialPort::ResourceError || e == QSerialPort::DeviceNotFoundError) {
            const QString reason = m_port.errorString();
            close();
            emit connectionLost(reason);
        }
    });

    // No RSP:READY after the reset delay (board did not reboot): probe it
    m_bootTimer.setSingleShot(true);
    m_bootTimer.setInterval(3000);
    connect(&m_bootTimer, &QTimer::timeout, this, [this] {
        if (!m_ready) send("CMD:PING");
    });
}

ArduinoController::~ArduinoController() {
    close();
}

QList<ArduinoController::PortInfo> ArduinoController::availablePorts() {
    QList<PortInfo> ports;
    for (const auto& info : QSerialPortInfo::availablePorts()) {
        // macOS lists every device twice (tty.* and cu.*): cu.* is the one to open
        if (info.portName().startsWith("tty.")) continue;
        if (info.portName().contains("Bluetooth") || info.portName().contains("debug-console")) continue;
        ports << PortInfo { info.portName(), info.description() };
    }
    return ports;
}

bool ArduinoController::open(const QString& portName, QString* error) {
    close();
    m_port.setPortName(portName);
    m_port.setBaudRate(115200);
    m_port.setDataBits(QSerialPort::Data8);
    m_port.setParity(QSerialPort::NoParity);
    m_port.setStopBits(QSerialPort::OneStop);
    m_port.setFlowControl(QSerialPort::NoFlowControl);

    if (!m_port.open(QIODevice::ReadWrite)) {
        if (error) *error = m_port.errorString();
        return false;
    }
    m_buffer.clear();
    m_bootTimer.start();
    return true;
}

void ArduinoController::close() {
    m_bootTimer.stop();
    if (m_port.isOpen()) m_port.close();
    m_moving = false;
    setReady(false);
}

bool ArduinoController::isOpen() const {
    return m_port.isOpen();
}

void ArduinoController::advanceFrames(int count) { startMove(QString("CMD:FRAME:%1").arg(count)); }
void ArduinoController::step(long steps)          { startMove(QString("CMD:STEP:%1").arg(steps)); }
void ArduinoController::home()                    { startMove("CMD:HOME"); }
void ArduinoController::zero()                    { send("CMD:ZERO"); }
void ArduinoController::stop()                    { send("CMD:STOP"); }
void ArduinoController::setDriverEnabled(bool on) { send(on ? "CMD:ENABLE" : "CMD:DISABLE"); }
void ArduinoController::setSpeed(double v)        { send(QString("CMD:SET_SPEED:%1").arg(v, 0, 'f', 1)); }
void ArduinoController::setAcceleration(double v) { send(QString("CMD:SET_ACCEL:%1").arg(v, 0, 'f', 1)); }
void ArduinoController::setFrameSteps(int steps)  { send(QString("CMD:SET_FRAME_STEPS:%1").arg(steps)); }
void ArduinoController::requestStatus()           { send("CMD:STATUS"); }
void ArduinoController::runContinuous(bool wait)  { startMove(wait ? "CMD:RUN:WAIT" : "CMD:RUN"); }
void ArduinoController::nextFrame()               { send("CMD:NEXT"); }
void ArduinoController::setHoldSteps(int steps)   { send(QString("CMD:SET_HOLD:%1").arg(steps)); }

void ArduinoController::startMove(const QString& command) {
    if (!m_ready) {
        emit errorReceived(tr("Arduino not ready"));
        return;
    }
    if (m_moving) {
        emit errorReceived("BUSY");
        return;
    }
    m_moving = true;
    send(command);
}

void ArduinoController::send(const QString& command) {
    if (!m_port.isOpen()) return;
    m_port.write(command.toLatin1() + '\n');
}

void ArduinoController::onReadyRead() {
    m_buffer += m_port.readAll();
    int newline;
    while ((newline = m_buffer.indexOf('\n')) >= 0) {
        const QString line = QString::fromLatin1(m_buffer.left(newline)).trimmed();
        m_buffer.remove(0, newline + 1);
        if (!line.isEmpty()) processLine(line);
    }
}

void ArduinoController::processLine(const QString& line) {
    emit lineReceived(line);
    if (!line.startsWith("RSP:")) return;   // human-readable output of the firmware

    const QStringList parts = line.split(':');
    const QString kind = parts.value(1);

    if (kind == "READY" || kind == "PONG") {
        m_bootTimer.stop();
        m_moving = false;
        setReady(true);
    } else if (kind == "DONE") {
        m_moving = false;
        emit moveFinished(parts.value(2).toLong());
    } else if (kind == "FRAME") {
        emit frameReached(parts.value(2).toInt(), parts.value(3).toLong());
    } else if (kind == "ERROR") {
        const QString reason = parts.mid(2).join(':');
        // A refused move never produces RSP:DONE; a disabled driver cancels the running one
        if (reason == "BUSY" || reason == "DISABLED" || reason.startsWith("UNKNOWN_CMD"))
            m_moving = false;
        emit errorReceived(reason);
    } else if (kind == "STATUS") {
        emit statusReceived(parts.value(2), parts.value(3).toLong(), parts.value(4).toInt());
    }
    // RSP:OK needs no handling
}

void ArduinoController::setReady(bool ready) {
    if (m_ready == ready) return;
    m_ready = ready;
    emit readyChanged(ready);
}
