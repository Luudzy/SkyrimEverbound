import { Injectable, OnDestroy } from '@angular/core';
import { TranslocoService } from '@ngneat/transloco';
import { BehaviorSubject, Subscription } from 'rxjs';
import { Player } from '../models/player';
import { PlayerList } from '../models/player-list';
import { PlayerManagerTab } from '../models/player-manager-tab.enum';
import { View } from '../models/view.enum';
import { UiRepository } from '../store/ui.repository';
import { ClientService } from './client.service';
import { PopupNotificationService } from './popup-notification.service';

@Injectable({
  providedIn: 'root',
})
export class PlayerListService implements OnDestroy {
  public playerList = new BehaviorSubject<PlayerList | undefined>(undefined);

  private debugSubscription: Subscription;
  private connectionSubscription: Subscription;
  private playerConnectedSubscription: Subscription;
  private playerDisconnectedSubscription: Subscription;
  private memberKickedSubscription: Subscription;
  private cellSubscription: Subscription;
  private partyInviteReceivedSubscription: Subscription;

  private readonly inviteRetryDelayMs = 3000;
  private readonly inviteRetryTimers = new Map<number, number>();

  private isConnect = false;

  constructor(
    private readonly clientService: ClientService,
    private readonly popupNotificationService: PopupNotificationService,
    private readonly uiRepository: UiRepository,
    private readonly translocoService: TranslocoService,
  ) {
    this.onDebug();
    this.onConnectionStateChanged();
    this.onPlayerConnected();
    this.onPlayerDisconnected();
    this.onMemberKicked();
    this.onCellChange();
    this.onPartyInviteReceived();
  }

  ngOnDestroy() {
    this.clearInviteRetryTimers();
    this.debugSubscription.unsubscribe();
    this.connectionSubscription.unsubscribe();
    this.playerConnectedSubscription.unsubscribe();
    this.playerDisconnectedSubscription.unsubscribe();
    this.memberKickedSubscription.unsubscribe();
    this.cellSubscription.unsubscribe();
    this.partyInviteReceivedSubscription.unsubscribe();
  }

  private onDebug() {
    this.debugSubscription = this.clientService.debugChange.subscribe(() => {
      console.log(this.playerList);
    });
  }

  private onConnectionStateChanged() {
    this.connectionSubscription =
      this.clientService.connectionStateChange.subscribe((connect: boolean) => {
        if (this.isConnect == connect) {
          return;
        }
        this.isConnect = connect;
        this.clearInviteRetryTimers();
        this.playerList.next(undefined);
        this.popupNotificationService.dismissPartyInvites();

        this.updatePlayerList();
      });
  }

  private onPlayerConnected() {
    this.playerConnectedSubscription =
      this.clientService.playerConnectedChange.subscribe((player: Player) => {
        const playerList = this.getPlayerList();

        if (playerList) {
          playerList.players.push(player);

          this.playerList.next(playerList);
        }
      });
  }

  private onPlayerDisconnected() {
    this.playerDisconnectedSubscription =
      this.clientService.playerDisconnectedChange.subscribe(
        (playerDisco: Player) => {
          this.clearInviteRetryTimer(playerDisco.id);
          this.popupNotificationService.dismissPartyInvites(playerDisco.id);
          const playerList = this.getPlayerList();

          if (playerList) {
            playerList.players = playerList.players.filter(
              player => player.id !== playerDisco.id,
            );

            this.playerList.next(playerList);
          }
        },
      );
  }

  private onMemberKicked() {
    this.memberKickedSubscription =
      this.clientService.memberKickedChange.subscribe((playerId: number) => {
        this.allowInviteRetry(playerId);
      });
  }

  private onCellChange() {
    this.cellSubscription = this.clientService.cellChange.subscribe(
      (player: Player) => {
        const playerList = this.getPlayerList();

        if (playerList) {
          const p = this.getPlayerById(player.id);
          if (p) {
            p.cellName = player.cellName;
          }
        }
      },
    );
  }

  private onPartyInviteReceived() {
    this.partyInviteReceivedSubscription =
      this.clientService.partyInviteReceivedChange.subscribe(
        (inviterId: number) => {
          if (!this.isConnect) {
            return;
          }
          const playerList = this.getPlayerList();

          if (playerList) {
            const invitingPlayer = this.getPlayerById(inviterId);
            if (!invitingPlayer) {
              return;
            }
            invitingPlayer.hasInvitedLocalPlayer = true;
            this.playerList.next(playerList);
            this.popupNotificationService.addPartyInvite(
              inviterId,
              invitingPlayer.name,
              () => {
                if (this.playerList.getValue()?.players.includes(invitingPlayer)) {
                  this.acceptPartyInvite(inviterId);
                }
              },
            );
          }
        },
      );
  }

  public getLocalPlayer(): Player {
    let localPlayerId = this.clientService.localPlayerId;
    return this.getPlayerById(localPlayerId);
  }

  public getPlayerList() {
    return this.createPlayerList(this.playerList.getValue());
  }

  public getListLength(): number {
    return this.getPlayerList() ? this.getPlayerList().players.length : 0;
  }

  private createPlayerList(playerList: PlayerList | undefined) {
    if (!playerList) {
      playerList = new PlayerList();
      this.playerList.next(playerList);
    }
    return this.playerList.getValue();
  }

  public updatePlayerList() {
    this.playerList.next(this.playerList.getValue());
  }

  public sendPartyInvite(inviteeId: number) {
    const invitee = this.getPlayerById(inviteeId);
    if (!this.isConnect || !invitee || invitee.hasBeenInvited) {
      return;
    }

    this.clearInviteRetryTimer(inviteeId);
    invitee.hasBeenInvited = true;
    // The server can decline the request without an acknowledgement. Allow a
    // retry after a short per-player cooldown even if no response arrives.
    this.inviteRetryTimers.set(
      inviteeId,
      window.setTimeout(() => this.allowInviteRetry(inviteeId), this.inviteRetryDelayMs),
    );
    this.updatePlayerList();
    this.clientService.createPartyInvite(inviteeId);
  }

  public acceptPartyInvite(inviterId: number) {
    const playerList = this.getPlayerList();

    const inviter = playerList?.players.find(player => player.id === inviterId);
    if (!inviter) {
      return;
    }

    inviter.hasInvitedLocalPlayer = false;
    this.clientService.acceptPartyInvite(inviterId);
    this.playerList.next(playerList);
  }

  public getPlayerById(playerId: number): Player {
    return this.getPlayerList().players.find(player => player.id === playerId);
  }

  private allowInviteRetry(playerId: number) {
    this.clearInviteRetryTimer(playerId);
    const player = this.playerList.getValue()?.players.find(p => p.id === playerId);
    if (player?.hasBeenInvited) {
      player.hasBeenInvited = false;
      this.updatePlayerList();
    }
  }

  private clearInviteRetryTimer(playerId: number) {
    window.clearTimeout(this.inviteRetryTimers.get(playerId));
    this.inviteRetryTimers.delete(playerId);
  }

  private clearInviteRetryTimers() {
    for (const timer of this.inviteRetryTimers.values()) {
      window.clearTimeout(timer);
    }
    this.inviteRetryTimers.clear();
  }

  public resetHasBeenInvitedFlags() {
    this.clearInviteRetryTimers();
    const playerList = this.playerList.getValue();

    if (playerList) {
      for (const player of playerList.players) {
        player.hasBeenInvited = false;
      }

      this.updatePlayerList();
    }
  }
}
