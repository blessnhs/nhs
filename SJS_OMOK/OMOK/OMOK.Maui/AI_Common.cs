using OMOK.Controls;
using OMOK.Network;
using OMOK.Popup;

namespace OMOK;

public class COMOKFACTORY
{
    public COMOK gomoku_Black = new();
    public COMOK gomoku_White = new();
    public CNORMAL general_Black = new();
    public CNORMAL general_White = new();
    public CBLACKSTONE renju_Black = new();

    public CGOMOKUAI gomokuAI_Black = new();
    public CGOMOKUAI gomokuAI_White = new();
    public CJENERALAI normalAI_Black = new();
    public CJENERALAI normalAI_White = new();
    public CRENJUBLACKAI renjuAI_Black = new();
    public CRENJUWHITEAI renjuAI_White = new();

    public COMOK? GetInstance(int type, int mode)
    {
        type = mode * 100 + type;
        return type switch
        {
            110 => gomokuAI_Black,
            131 or 111 => gomoku_White,
            120 => normalAI_Black,
            121 => general_White,
            130 => renjuAI_Black,

            210 => gomoku_Black,
            211 => gomokuAI_White,
            220 => general_Black,
            221 => normalAI_White,
            230 => renju_Black,
            231 => renjuAI_White,

            410 or 510 or 310 => gomoku_Black,
            431 or 531 or 331 or 411 or 511 or 311 => gomoku_White,
            420 or 520 or 320 => general_Black,
            421 or 521 or 321 => general_White,
            430 or 530 or 330 => renju_Black,
            _ => null
        };
    }
}

public class AI
{
    public OmokBoardView? _renderer;
    public event Action<eTeam>? TurnChanged;

    int curStone;
    int x, y;
    public bool isComputer;
    bool passTriggerOn;
    int passCount;
    int[] stoneState = new int[2];

    COMOKFACTORY factory = new();
    COMOK?[] pOmok = new COMOK?[2];

    public int aix = -1, aiy = -1;

    public void Init(int mode, OmokBoardView? renderer)
    {
        x = y = ConstValue.CENTER;
        passTriggerOn = false;
        passCount = 0;
        stoneState[0] = 0;
        stoneState[1] = 0;
        isComputer = mode == 2;
        curStone = mode == 4 ? (int)V1.BLACK_STONE : (int)V1.WHITE_STONE;

        if (mode == 5)
            pOmok[curStone]?.initOmok((int)V1.WHITE_STONE);
        else
            pOmok[curStone]?.initOmok((int)V1.BLACK_STONE);

        if (mode == 5)
            renderer?.UpdateStone(x, y, eTeam.White, true);
        else
            renderer?.UpdateStone(x, y, eTeam.Black, true);
    }

    void InitGame(int mode, bool ispvp = false)
    {
        Init(mode, _renderer);

        if (!ispvp)
            User.Color = mode == 1 ? eTeam.White : eTeam.Black;

        if (User.Color == eTeam.Black)
        {
            TurnChanged?.Invoke(eTeam.Black);
            if (ispvp)
                NetProcess.SendOmokMove(x - 1, y - 1, User.Color);
        }
        else
        {
            TurnChanged?.Invoke(eTeam.White);
        }
    }

    void ChangeStone(int mode)
    {
        if (mode == 4) curStone = (int)V1.BLACK_STONE;
        else if (mode == 5) curStone = (int)V1.WHITE_STONE;
        else curStone = (curStone + 1) % 2;

        if (mode == 1 || mode == 2) isComputer = !isComputer;
        if (passTriggerOn) passCount++;
    }

    int CheckKey(int mode, bool isSend = false)
    {
        if (isComputer)
        {
            var aiStone = pOmok[curStone];
            if (aiStone == null) return 0;
            var ret = aiStone.placement(x, y, curStone);
            aiStone.getXY(ref x, ref y);

            if (ret != 11 && !isSend)
                _renderer?.UpdateStone(x, y, curStone == 0 ? eTeam.Black : eTeam.White, true);

            if (isSend)
                NetProcess.SendOmokMove(x - 1, y - 1, User.Color);

            return ret;
        }
        else if (aix != -1 && aiy != -1)
        {
            x = aix + 1;
            y = aiy + 1;
            aix = aiy = -1;

            var playerStone = pOmok[curStone];
            if (playerStone == null) return 0;
            var ret = playerStone.placement(x, y, curStone);
            if (ret != 11 && ret != 10 && !isSend)
                _renderer?.UpdateStone(x, y, curStone == 0 ? eTeam.Black : eTeam.White, true);

            if (isSend)
                NetProcess.SendOmokMove(x - 1, y - 1, User.Color == eTeam.White ? eTeam.Black : eTeam.White);

            return ret;
        }

        return 0;
    }

    public bool PlaygameLoop(Microsoft.Maui.Controls.Page page, int mode, bool isSend = false)
    {
        int result = CheckKey(mode, isSend);
        if (isComputer) pOmok[curStone]?.getXY(ref x, ref y);

        switch (result)
        {
            case 15:
                bool isWin = (curStone == 0 && User.Color == eTeam.Black) ||
                             (curStone != 0 && User.Color == eTeam.White);
                if (!User.Auto)
                    _ = Navigation.PopupNavigation.Instance.PushAsync(new AIGameResultPopup(isWin));
                return false;

            case 17:
                if (!passTriggerOn) passTriggerOn = true;
                stoneState[curStone]++;
                if (mode == 1 || mode == 2)
                    stoneState[(curStone + 1) % 2]++;
                ChangeStone(mode);
                break;

            case 16:
                ChangeStone(mode);
                TurnChanged?.Invoke(curStone == 0 ? eTeam.Black : eTeam.White);
                break;
        }

        return true;
    }

    public void PlayGame(int type, int mode, bool ispvp = false)
    {
        pOmok[0] = factory.GetInstance(type * 10 + 0, mode);
        pOmok[1] = factory.GetInstance(type * 10 + 1, mode);
        InitGame(mode, ispvp);
    }
}
