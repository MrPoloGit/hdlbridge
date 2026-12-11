entity gen is
    generic (
        WIDTH : integer := 8
    );
    port (
        a : in  std_logic_vector(WIDTH - 1 downto 0);
        b : in  std_logic_vector(WIDTH - 1 downto 0);
        sel : in std_logic;
        y : out std_logic_vector(WIDTH - 1 downto 0)
    );
end entity gen;

architecture rtl of gen is
    signal count : std_logic_vector(WIDTH - 1 downto 0);
begin
    y <= a when sel = '1' else b;
    count <= (others => '0');
end architecture rtl;
