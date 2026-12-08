import { BusinessError } from '@kit.BasicServicesKit';
import { display, window } from '@kit.ArkUI';
import session from 'libmain.so';

@Entry
@Component
struct Index {
  aboutToAppear(): void {
    // 屏幕支持的刷新率只能在 ArkTS 侧取到；SDL 用它拼显示模式表，
    // 引擎才能在独占全屏里选到 90/120/144 这些模式。
    try {
      const displayInfo = display.getDefaultDisplaySync();
      const refreshRates = displayInfo.supportedRefreshRates;
      if (refreshRates !== undefined && refreshRates.length > 0) {
        session.setDisplayRefreshRates(refreshRates);
      }
    } catch (error) {
      const err = error as BusinessError;
      console.error(`QmClient refresh rate query failed: ${err.code} ${err.message}`);
    }
    window.getLastWindow(getContext(this)).then((win: window.Window) => {
      win.setPreferredOrientation(window.Orientation.LANDSCAPE);
      win.setWindowLayoutFullScreen(true);
      win.setWindowSystemBarEnable([]);
      win.setWindowKeepScreenOn(true);
    }).catch((error: BusinessError) => {
      console.error(`QmClient window setup failed: ${error.code} ${error.message}`);
    });
  }

  onBackPress(): boolean {
    session.sendEscapeKey();
    return true;
  }

  build() {
    Stack() {
      XComponent({
        id: 'SDL_XComponent',
        type: XComponentType.SURFACE,
        libraryname: 'SDL3'
      })
        .focusable(true)
        .defaultFocus(true)
        .width('100%')
        .height('100%')
    }
    .width('100%')
    .height('100%')
    .backgroundColor(Color.Black)
  }
}
