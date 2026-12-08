import type { abilityAccessCtrl, UIAbility } from '@kit.AbilityKit';
import type { i18n } from '@kit.LocalizationKit';
import type { inputMethod } from '@kit.IMEKit';
import type pointer from '@ohos.multimodalInput.pointer';

export const provideArkTSObjects: (ability: UIAbility, manager: abilityAccessCtrl.AtManager,
  locale: typeof i18n.System, setPointerVisible: typeof pointer.setPointerVisibleSync,
  inputController: inputMethod.InputMethodController) => void;
