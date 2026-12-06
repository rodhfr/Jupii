# Compilar e atualizar

Sempre que adicionar uma funcionalidade, ou quando o usuário disser
**“compilar e atualizar”**, compile as alterações atuais, gere o Flatpak e instale
ou atualize a versão local do Jupii. Faça isso na mesma tarefa, sem esperar um
pedido separado para atualizar.

- Use `flatpak/net.mkiol.Jupii.yaml` e instale no escopo do usuário (`--user`).
- Prepare as ferramentas e o SDK necessários e reutilize o cache de compilação.
- Execute os testes pertinentes e corrija os erros de compilação antes de instalar.
- Preserve as configurações e a fila existentes; não desinstale com `--delete-data`.
- Após instalar, reinicie o Jupii se ele estiver aberto ou inicie-o se estiver
  fechado. Se ele for executado pelo serviço de usuário `jupii.service`, use
  `systemctl --user restart jupii.service`.
- Confira a versão instalada e verifique que a nova versão iniciou. Quando
  possível, teste a funcionalidade no app atualizado. Relate qualquer
  impedimento concreto ou parte que não foi possível validar.

Antes do build, atualize as versões fixadas de yt-dlp, yt-dlp-ejs e Deno
com o script abaixo. Se a consulta falhar, preserve o manifesto atual e
resolva o erro antes de prosseguir.

Na raiz do repositório, use este comando para reutilizar o cache local:

```sh
python3 tools/update_flatpak_ytdlp.py && \
flatpak run org.flatpak.Builder --user --install --force-clean --ccache --jobs=2 \
  --default-branch=stable \
  --state-dir="$HOME/.cache/jupii-flatpak/state" \
  --repo="$HOME/.cache/jupii-flatpak/repo" \
  "$HOME/.cache/jupii-flatpak/build" flatpak/net.mkiol.Jupii.yaml
```

Se necessário, instale antes as ferramentas com
`flatpak install --user flathub org.flatpak.Builder org.kde.Sdk//5.15-25.08`.
