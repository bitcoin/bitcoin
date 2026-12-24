#include <qt/biometricauth.h>
#include <LocalAuthentication/LocalAuthentication.h>
#include <QDebug>
#include <QCoreApplication>
#include <QPointer>

class BiometricAuthPrivate {
public:
    explicit BiometricAuthPrivate(BiometricAuth *q) : q_ptr(q) {}

   void authenticate(const QString &reason) {
        LAContext *context = [[LAContext alloc] init];
        NSError *error = nil;

        if ([context canEvaluatePolicy:LAPolicyDeviceOwnerAuthenticationWithBiometrics error:&error]) {
            QPointer<BiometricAuth> guard(q_ptr);

            [context evaluatePolicy:LAPolicyDeviceOwnerAuthenticationWithBiometrics
                    localizedReason:reason.toNSString()
                            reply:^(BOOL success, NSError *authError) {
                // Copy what we need; do not capture this or q_ptr
                QString errorMsg = authError
                    ? QString::fromNSString(authError.localizedDescription)
                    : QString();
                bool userCancel = authError && (authError.code == LAErrorUserCancel);

                QMetaObject::invokeMethod(guard.data(), [guard, success, userCancel, errorMsg]() {
                    if (!guard) return;

                    if (success) {
                        Q_EMIT guard->authenticationSucceeded();
                    } else if (userCancel) {
                        Q_EMIT guard->authenticationCanceled();
                    } else {
                        Q_EMIT guard->authenticationFailed(errorMsg);
                    }
                }, Qt::QueuedConnection);
            }];
        } else {
            QString msg = error
                ? QString::fromNSString(error.localizedDescription)
                : QString("Biometric authentication not available");
            qDebug() << msg;
            Q_EMIT q_ptr->authenticationFailed(msg);
        }
    }

private:
    BiometricAuth *q_ptr;
};

BiometricAuth::BiometricAuth(QObject *parent)
    : QObject(parent),
      dPriv_ptr(new BiometricAuthPrivate(this))
{
}

BiometricAuth::~BiometricAuth()
{
    delete dPriv_ptr;
}

void BiometricAuth::authenticate(const QString &reason)
{
    dPriv_ptr->authenticate(reason);
}
