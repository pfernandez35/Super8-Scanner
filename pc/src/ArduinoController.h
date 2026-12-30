#pragma once

#include <QObject>
#include <QSerialPort>
#include <QString>
#include <QStringList>
#include <QTimer>

// Talks to scanner_firmware.ino over USB serial (115200 baud, one command per line).
// See the protocol table at the top of the firmware.
class ArduinoController : public QObject {
    Q_OBJECT

public:
    struct PortInfo {
        QString name;          // e.g. cu.usbmodem1101
        QString description;   // e.g. "Arduino Uno"
    };

    explicit ArduinoController(QObject* parent = nullptr);
    ~ArduinoController() override;

    static QList<PortInfo> availablePorts();

    bool open(const QString& portName, QString* error);
    void close();
    bool isOpen() const;
    bool isReady() const { return m_ready; }
    bool isMoving() const { return m_moving; }

    void advanceFrames(int count);   // CMD:FRAME:<count>
    void step(long steps);           // CMD:STEP:<n>
    void home();
    void zero();
    void stop();
    void setDriverEnabled(bool enabled);
    void setSpeed(double stepsPerSecond);
    void setAcceleration(double stepsPerSecond2);
    void setFrameSteps(int steps);
    void requestStatus();

    // Continuous mode (see the firmware): the motor turns without stopping and
    // frameReached() fires at every frame; nextFrame() allows it past the next one.
    void runContinuous(bool waitForPc);   // CMD:RUN[:WAIT], ends with moveFinished() after stop()
    void nextFrame();                // CMD:NEXT
    void setHoldSteps(int steps);    // CMD:SET_HOLD:<steps>

signals:
    void readyChanged(bool ready);
    void moveFinished(long position);
    void frameReached(int frame, long position);
    void errorReceived(const QString& reason);
    void statusReceived(const QString& state, long position, int frameSteps);
    void lineReceived(const QString& line);
    void connectionLost(const QString& reason);

private:
    void onReadyRead();
    void processLine(const QString& line);
    void send(const QString& command);
    void startMove(const QString& command);
    void setReady(bool ready);

    QSerialPort m_port;
    QByteArray  m_buffer;
    QTimer      m_bootTimer;    // the Uno reboots when the port opens
    bool        m_ready  = false;
    bool        m_moving = false;
};
