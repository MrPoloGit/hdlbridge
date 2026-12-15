-- Names written in other cases than declared, and constructs that must not add lint warnings.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity stage is
    generic (Width : natural := 4);
    port (Din : in std_logic_vector(Width-1 downto 0);
          Qout : out std_logic_vector(Width-1 downto 0));
end entity;

architecture rtl of stage is
begin
    QOUT <= not DIN;
end architecture;

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity name_case is
    generic (Lanes : natural := 2; Bits : natural := 8);
    port (
        Clk, Rst, Go : in  std_logic;
        A            : in  std_logic_vector(7 downto 0);
        Wide         : in  std_logic_vector(Bits-1 downto 0);
        Any_Wide     : out std_logic;
        Y, Inverted  : out std_logic_vector(7 downto 0);
        Parity, Busy : out std_logic;
        Big          : out std_logic;
        Fill         : out std_logic_vector(3 downto 0);
        State_Code   : out std_logic_vector(1 downto 0)
    );
end entity;

architecture rtl of name_case is
    type state_t is (Idle, Run, Done);
    signal State : state_t;
    signal Pick  : std_logic_vector(7 downto 0);
    signal Total : integer;

    function above(n : integer) return std_logic is
    begin
        if n > 9 then
            return '1';
        end if;
        return '0';
    end function;

    function any_of(x : std_logic_vector) return std_logic is
        variable Seen : std_logic := '0';
    begin
        for Idx in X'range loop
            SEEN := seen or x(IDX);
        end loop;
        return Seen;
    end function;

    function spread(d : std_logic; n : natural) return std_logic_vector is
        variable v : std_logic_vector(n-1 downto 0);
    begin
        v := (others => d);
        return v;
    end function;
begin
    per_lane: for i in 0 to LANES-1 generate
        one: entity work.STAGE
            generic map (WIDTH => 4)
            port map (DIN => a(4*I+3 downto 4*I), qout => INVERTED(4*i+3 downto 4*I));
    end generate;

    -- every path assigns 'pick', however it is spelled
    process (go, A)
    begin
        if GO = '1' then
            PICK <= a;
        else
            pick <= not A;
        end if;
    end process;
    Y <= pick;

    process (a)
        variable r : std_logic;
    begin
        r := '0';
        for k in 0 to BITS-1 loop
            R := r xor a(K);
        end loop;
        parity <= R;
    end process;

    any_wide <= any_of(WIDE);

    total <= to_integer(unsigned(A));
    big <= above(to_integer(unsigned(a))) and above(TOTAL);
    fill <= spread(Go, 4);

    process (clk)
    begin
        if rising_edge(CLK) then
            if rst = '1' then
                state <= IDLE;
            else
                case STATE is
                    when idle =>
                        if go = '1' then
                            State <= run;
                        end if;
                    when RUN =>
                        state <= done;
                    when Done =>
                        sTate <= idle;
                end case;
            end if;
        end if;
    end process;

    process (state)
    begin
        case state is
            when idle => state_code <= "00"; busy <= '0';
            when run  => STATE_CODE <= "01"; BUSY <= '1';
            when done => State_Code <= "10"; Busy <= '1';
        end case;
    end process;
end architecture;
