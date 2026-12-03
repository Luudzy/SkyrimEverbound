import {
  ChangeDetectionStrategy,
  ChangeDetectorRef,
  Component,
  OnInit,
} from '@angular/core';
import { takeUntil } from 'rxjs';
import { fadeInOutAnimation } from '../../animations/fade-in-out.animation';
import { PopupNotification } from '../../models/popup-notification';
import { DestroyService } from '../../services/destroy.service';
import { GroupService } from '../../services/group.service';
import { PartyHintService } from '../../services/party-hint.service';
import { PopupNotificationService } from '../../services/popup-notification.service';
import { Sound, SoundService } from '../../services/sound.service';

@Component({
  selector: 'app-notification-popup-container',
  templateUrl: './notification-popup-container.component.html',
  styleUrls: ['./notification-popup-container.component.scss'],
  animations: [fadeInOutAnimation],
  providers: [DestroyService],
  changeDetection: ChangeDetectionStrategy.OnPush,
})
export class NotificationPopupContainerComponent implements OnInit {
  notifications: PopupNotification[] = [];

  constructor(
    private readonly destroy$: DestroyService,
    private readonly groupService: GroupService,
    private readonly partyHintService: PartyHintService,
    private readonly popupNotificationService: PopupNotificationService,
    private readonly cdr: ChangeDetectorRef,
    private readonly soundService: SoundService,
  ) {}

  ngOnInit() {
    this.popupNotificationService.message$
      .pipe(takeUntil(this.destroy$))
      .subscribe((notification: PopupNotification) => {
        this.create(notification);
      });
    this.popupNotificationService.messagesCleared$
      .pipe(takeUntil(this.destroy$))
      .subscribe(() => {
        this.removeAll();
      });
    this.popupNotificationService.partyInvitesDismissed$
      .pipe(takeUntil(this.destroy$))
      .subscribe(inviterId => {
        this.notifications = this.notifications.filter(popup =>
          popup.partyInviterId === undefined ||
          (inviterId !== undefined && popup.partyInviterId !== inviterId),
        );
        this.cdr.detectChanges();
      });
  }

  create(notification: PopupNotification) {
    const inviterId = notification.partyInviterId;
    if (inviterId !== undefined && this.notifications.some(popup => popup.partyInviterId === inviterId)) {
      return;
    }

    this.notifications = [...this.notifications, notification];
    this.cdr.detectChanges();
    this.soundService.play(Sound.Focus);
  }

  remove(notification: PopupNotification) {
    const index = this.notifications.indexOf(notification);
    if (index < 0) {
      return;
    }
    this.notifications.splice(index, 1);
    this.notifications = [...this.notifications];

    this.cdr.detectChanges();
  }

  removeAll() {
    this.notifications = [];
    this.cdr.detectChanges();
  }
}
