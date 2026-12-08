import { BusinessError } from '@kit.BasicServicesKit';
import { window } from '@kit.ArkUI';
import session from 'libmain.so';

@Entry
@Component
struct Index {
  aboutToAppear(): void {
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
